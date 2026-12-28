#include "platform/clipboard.h"
#include "platform/files.h"
#include <chrono>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <GLFW/glfw3.h>

#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <X11/Xatom.h>

// The clipboard of X is a talk with the program that copied. This one has a connection of its own, so that it can wait for that
// program no longer than a moment, without taking the events of the window.
// @ref https://tronche.com/gui/x/icccm/sec-2.html

namespace next {
namespace {

constexpr auto kPatience = std::chrono::milliseconds(500); // for each answer
constexpr size_t kLargest = 64u << 20;
/// What one reading of a property takes, in units of 4 bytes.
constexpr long kPart = 1 << 16;
/// The bits of a name of a window that are the program's own, at least.
constexpr int kOwnBits = 18;

/// The editor copies only text, and it cannot answer itself while it waits here. X gives each program names that begin alike.
bool IsOfEditor(Window owner) {
    GLFWwindow* const window = glfwGetCurrentContext();
    return window && owner >> kOwnBits == glfwGetX11Window(window) >> kOwnBits;
}

class Selection {
public:
    Selection() : m_display(XOpenDisplay(nullptr)) {
        if (!m_display) return;
        m_clipboard = XInternAtom(m_display, "CLIPBOARD", False);
        m_property = XInternAtom(m_display, "NEXTEDITOR_CLIPBOARD", False);
        m_incremental = XInternAtom(m_display, "INCR", False);
        const Window owner = XGetSelectionOwner(m_display, m_clipboard);
        if (owner == None || IsOfEditor(owner)) return;
        m_window = XCreateSimpleWindow(m_display, DefaultRootWindow(m_display), 0, 0, 1, 1, 0, 0, 0);
        XSelectInput(m_display, m_window, PropertyChangeMask);
    }
    ~Selection() {
        if (m_window) XDestroyWindow(m_display, m_window);
        if (m_display) XCloseDisplay(m_display);
    }
    Selection(const Selection&) = delete;
    Selection& operator=(const Selection&) = delete;

    /// What was copied, in the form of this name. Empty when it is not there in this form, or the program does not answer.
    std::string Read(const char* form) {
        if (!m_window) return {};
        XDeleteProperty(m_display, m_window, m_property);
        XConvertSelection(m_display, m_clipboard, XInternAtom(m_display, form, False), m_property, m_window, CurrentTime);
        const std::optional<XEvent> answer = Wait(SelectionNotify);
        if (!answer || answer->xselection.property == None) return {};
        std::string data;
        const std::optional<Atom> type = Take(data);
        if (!type) return {};
        if (*type != m_incremental) return data;
        // A large one comes in parts: each time the last is taken away, the next is written, and an empty one ends them.
        data.clear();
        while (data.size() <= kLargest) {
            const std::optional<XEvent> change = Wait(PropertyNotify);
            if (!change) return {};
            if (change->xproperty.atom != m_property || change->xproperty.state != PropertyNewValue) continue;
            const size_t before = data.size();
            if (!Take(data)) continue; // told late of a part that is taken already
            if (data.size() == before) return data;
        }
        return {};
    }

private:
    std::optional<XEvent> Wait(int type) const {
        const auto until = std::chrono::steady_clock::now() + kPatience;
        XEvent event;
        while (!XCheckTypedWindowEvent(m_display, m_window, type, &event)) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
            if (left <= 0) return std::nullopt;
            pollfd connection{ConnectionNumber(m_display), POLLIN, 0};
            poll(&connection, 1, static_cast<int>(left));
        }
        return event;
    }

    /// Adds the property to `data` and takes it away. Returns its type, or nothing when it is not there.
    std::optional<Atom> Take(std::string& data) const {
        std::optional<Atom> found;
        long from = 0;
        unsigned long left = 1;
        while (left && data.size() <= kLargest) {
            Atom type = None;
            int format = 0;
            unsigned long count = 0;
            unsigned char* value = nullptr;
            if (XGetWindowProperty(m_display, m_window, m_property, from, kPart, False, AnyPropertyType, &type, &format, &count, &left, &value) != Success || type == None) {
                if (value) XFree(value);
                break;
            }
            found = type;
            if (format == 8) data.append(reinterpret_cast<const char*>(value), count);
            XFree(value);
            from += static_cast<long>(count * format / 32);
        }
        XDeleteProperty(m_display, m_window, m_property);
        XFlush(m_display);
        return found;
    }

    Display* m_display;
    Window m_window = 0;
    Atom m_clipboard = None;
    Atom m_property = None;
    Atom m_incremental = None;
};

int Digit(char letter) {
    if (letter >= '0' && letter <= '9') return letter - '0';
    const char small = static_cast<char>(letter | 0x20);
    return small >= 'a' && small <= 'f' ? small - 'a' + 10 : -1;
}

/// The path of "file:///home/a%20b", and nothing for another kind of address.
std::optional<std::string> PathOf(std::string_view address) {
    if (!address.starts_with("file://")) return std::nullopt;
    address.remove_prefix(7);
    if (address.starts_with("localhost/")) address.remove_prefix(9);
    if (!address.starts_with('/')) return std::nullopt;
    std::string path;
    for (size_t i = 0; i < address.size(); ++i) {
        const bool isCoded = address[i] == '%' && i + 2 < address.size() && Digit(address[i + 1]) >= 0 && Digit(address[i + 2]) >= 0;
        if (!isCoded) {
            path += address[i];
            continue;
        }
        path += static_cast<char>(Digit(address[i + 1]) * 16 + Digit(address[i + 2]));
        i += 2;
    }
    return path;
}

/// One address in each line. The other lines, such as "copy" or a comment, are not addresses.
std::vector<std::filesystem::path> FilesIn(std::string_view list) {
    std::vector<std::filesystem::path> files;
    while (!list.empty()) {
        const size_t end = std::min(list.find('\n'), list.size());
        std::string_view line = list.substr(0, end);
        list.remove_prefix(std::min(end + 1, list.size()));
        while (!line.empty() && (line.back() == '\r' || line.back() == '\0')) line.remove_suffix(1);
        if (const std::optional<std::string> path = PathOf(line)) files.push_back(PathFrom(*path));
    }
    return files;
}

} // namespace

std::vector<std::filesystem::path> ClipboardFiles() {
    Selection selection;
    for (const char* form : {"x-special/gnome-copied-files", "text/uri-list"})
        if (const std::vector<std::filesystem::path> files = FilesIn(selection.Read(form)); !files.empty()) return files;
    return {};
}

std::vector<unsigned char> ClipboardPicture() {
    const std::string data = Selection().Read("image/png");
    return {data.begin(), data.end()};
}

} // namespace next
