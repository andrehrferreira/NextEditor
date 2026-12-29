#include "platform/clipboard.h"
#include "platform/files.h"
#include "platform/read_picture.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <poll.h>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <xcb/xcb.h>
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

/// The text that the editor copied is with its window, which cannot answer itself while it waits here. X gives each program names that begin alike.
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
        m_owner = XGetSelectionOwner(m_display, m_clipboard);
        if (m_owner == None || IsOfEditor(m_owner)) return;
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
        m_isSilent |= !answer;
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

    /// The program that copied did not answer.
    bool IsSilent() const { return m_isSilent; }
    /// Takes it out for all programs. False when another one copied since this began.
    bool Empty() {
        if (!m_window || XGetSelectionOwner(m_display, m_clipboard) != m_owner) return false;
        XSetSelectionOwner(m_display, m_clipboard, None, CurrentTime);
        XSync(m_display, False);
        return true;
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
        if (found) XDeleteProperty(m_display, m_window, m_property); // else the next part, which can arrive just now, would be lost
        XFlush(m_display);
        return found;
    }

    Display* m_display;
    Window m_window = 0;
    Window m_owner = None;
    bool m_isSilent = false;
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

/// "file:///home/a%20b" for "/home/a b".
std::string AddressOf(const std::filesystem::path& file) {
    constexpr std::string_view kPlain = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~/", kDigits = "0123456789ABCDEF";
    std::string address = "file://";
    for (const char letter : file.lexically_normal().native()) {
        const auto byte = static_cast<unsigned char>(letter);
        if (kPlain.contains(letter)) address += letter;
        else address += '%', address += kDigits[byte >> 4], address += kDigits[byte & 15];
    }
    return address;
}

constexpr const char *kGnomeFiles = "x-special/gnome-copied-files", *kFiles = "text/uri-list", *kKdeCut = "application/x-kde-cutselection", *kPicture = "image/png";

// ─── What the editor gives ──────────────────────────────────────────────────

/// One copy in each form that other programs can ask for.
using Copied = std::vector<std::pair<std::string, std::string>>;

struct FreeAnswer {
    void operator()(void* answer) const { std::free(answer); }
};
template <typename T>
using Answer = std::unique_ptr<T, FreeAnswer>;

/// On X the program that copied answers those who paste, for as long as nobody else copies. This one has a thread for that, so
/// that a paste elsewhere does not wait for the window. It speaks through xcb, where a program that went away in the middle is an
/// answer: Xlib ends the editor then. It lives until the program ends.
class Giver {
public:
    static Giver& Get() {
        static Giver* const giver = new Giver; // its thread waits in it until the end
        return *giver;
    }

    bool Give(Copied copied) {
        if (!m_isOpen) return false;
        const std::scoped_lock lock(m_mutex);
        m_copied.clear();
        for (auto& [form, data] : copied) m_copied.push_back({AtomOf(form), std::make_shared<const std::string>(std::move(data))});
        xcb_set_selection_owner(m_connection, m_window, m_clipboard, XCB_CURRENT_TIME);
        ++m_version;
        if (Owner() == m_window) return true;
        m_copied.clear();
        return false;
    }

    /// The editor hears only of the copies after its own.
    unsigned long Version() const { return m_version; }

private:
    using Data = std::shared_ptr<const std::string>;
    /// A large copy goes in parts: each time the other program takes one away, the next is written.
    struct Transfer {
        xcb_window_t window = 0;
        xcb_atom_t property = 0, form = 0;
        Data data;
        size_t from = 0;
        std::chrono::steady_clock::time_point since;
    };
    static constexpr size_t kLargestPart = 1u << 18;
    static constexpr std::chrono::seconds kGivesUp{10};

    Giver() : m_connection(xcb_connect(nullptr, nullptr)) {
        if (xcb_connection_has_error(m_connection)) return;
        const xcb_screen_t* const screen = xcb_setup_roots_iterator(xcb_get_setup(m_connection)).data;
        m_window = xcb_generate_id(m_connection);
        xcb_create_window(m_connection, 0, m_window, screen->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_ONLY, XCB_COPY_FROM_PARENT, 0, nullptr);
        m_clipboard = AtomOf("CLIPBOARD"), m_targets = AtomOf("TARGETS"), m_incremental = AtomOf("INCR");
        m_isOpen = true;
        std::thread([this] { Answers(); }).detach();
    }

    xcb_atom_t AtomOf(std::string_view name) const {
        const Answer<xcb_intern_atom_reply_t> atom(xcb_intern_atom_reply(m_connection, xcb_intern_atom(m_connection, 0, static_cast<uint16_t>(name.size()), name.data()), nullptr));
        return atom ? atom->atom : static_cast<xcb_atom_t>(XCB_ATOM_NONE);
    }

    xcb_window_t Owner() const {
        const Answer<xcb_get_selection_owner_reply_t> owner(xcb_get_selection_owner_reply(m_connection, xcb_get_selection_owner(m_connection, m_clipboard), nullptr));
        return owner ? owner->owner : static_cast<xcb_window_t>(XCB_NONE);
    }

    void Answers() {
        while (const Answer<xcb_generic_event_t> event{xcb_wait_for_event(m_connection)}) {
            switch (event->response_type & 0x7F) {
            case XCB_SELECTION_REQUEST: Send(reinterpret_cast<const xcb_selection_request_event_t&>(*event)); break;
            case XCB_PROPERTY_NOTIFY: SendNextPart(reinterpret_cast<const xcb_property_notify_event_t&>(*event)); break;
            case XCB_SELECTION_CLEAR: {
                const std::scoped_lock lock(m_mutex);
                if (Owner() == m_window) break; // the editor copied again since
                m_copied.clear(), ++m_version;
                break;
            }
            default: break; // also what went wrong with a program that is not there any more
            }
            std::erase_if(m_transfers, [](const Transfer& each) { return std::chrono::steady_clock::now() - each.since > kGivesUp; });
            xcb_flush(m_connection);
        }
    }

    void Send(const xcb_selection_request_event_t& asked) {
        const xcb_atom_t property = asked.property ? asked.property : asked.target; // the way of old programs
        xcb_selection_notify_event_t answer{};
        answer.response_type = XCB_SELECTION_NOTIFY;
        answer.time = asked.time, answer.requestor = asked.requestor, answer.selection = asked.selection, answer.target = asked.target;
        if (WriteTo(asked.requestor, property, asked.target)) answer.property = property;
        xcb_send_event(m_connection, 0, asked.requestor, XCB_EVENT_MASK_NO_EVENT, reinterpret_cast<const char*>(&answer));
    }

    bool WriteTo(xcb_window_t window, xcb_atom_t property, xcb_atom_t form) {
        const std::scoped_lock lock(m_mutex);
        if (form == m_targets) {
            std::vector<xcb_atom_t> forms{m_targets};
            for (const auto& [each, data] : m_copied) forms.push_back(each);
            xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, window, property, XCB_ATOM_ATOM, 32, static_cast<uint32_t>(forms.size()), forms.data());
            return !m_copied.empty();
        }
        const auto found = std::ranges::find(m_copied, form, &std::pair<xcb_atom_t, Data>::first);
        if (found == m_copied.end()) return false;
        const Data& data = found->second;
        if (data->size() <= PartSize()) {
            xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, window, property, form, 8, static_cast<uint32_t>(data->size()), data->data());
            return true;
        }
        const uint32_t size = static_cast<uint32_t>(data->size()), changes = XCB_EVENT_MASK_PROPERTY_CHANGE;
        xcb_change_window_attributes(m_connection, window, XCB_CW_EVENT_MASK, &changes);
        xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, window, property, m_incremental, 32, 1, &size);
        std::erase_if(m_transfers, [&](const Transfer& each) { return each.window == window && each.property == property; }); // it gave up and asks again
        m_transfers.push_back({window, property, form, data, 0, std::chrono::steady_clock::now()});
        return true;
    }

    void SendNextPart(const xcb_property_notify_event_t& change) {
        if (change.state != XCB_PROPERTY_DELETE) return;
        const auto found = std::ranges::find_if(m_transfers, [&](const Transfer& each) { return each.window == change.window && each.property == change.atom; });
        if (found == m_transfers.end()) return;
        const size_t size = std::min(found->data->size() - found->from, PartSize()); // an empty one says that it was the last
        xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, found->window, found->property, found->form, 8, static_cast<uint32_t>(size), found->data->data() + found->from);
        found->from += size, found->since = std::chrono::steady_clock::now();
        if (size) return;
        m_transfers.erase(found);
        const uint32_t nothing = 0;
        if (std::ranges::find(m_transfers, change.window, &Transfer::window) == m_transfers.end()) xcb_change_window_attributes(m_connection, change.window, XCB_CW_EVENT_MASK, &nothing);
    }

    size_t PartSize() const { return std::min(kLargestPart, size_t{xcb_get_maximum_request_length(m_connection)} * 4 - 64); }

    xcb_connection_t* const m_connection;
    bool m_isOpen = false;
    xcb_window_t m_window = 0;
    xcb_atom_t m_clipboard = 0, m_targets = 0, m_incremental = 0;
    std::atomic<unsigned long> m_version = 1;
    /// For what is copied. The transfers are only of the thread.
    std::mutex m_mutex;
    std::vector<std::pair<xcb_atom_t, Data>> m_copied;
    std::vector<Transfer> m_transfers;
};

/// What a hidden editor copied, instead of the clipboard.
struct OwnClipboard {
    std::atomic<bool> isUsed = false;
    std::mutex mutex;
    std::vector<unsigned char> png;
    FilesToPaste files;
    unsigned long version = 1;
    /// Until then it answers as if another program had it.
    std::chrono::steady_clock::time_point heldUntil;

    bool IsHeld() const { return std::chrono::steady_clock::now() < heldUntil; }
};

OwnClipboard& Own() {
    static OwnClipboard own;
    return own;
}

std::vector<unsigned char>& PngIn(void* memory) { return *static_cast<std::vector<unsigned char>*>(memory); }

} // namespace

std::vector<std::filesystem::path> ClipboardFiles() {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        return Own().files.files;
    }
    Selection selection;
    for (const char* form : {kGnomeFiles, kFiles})
        if (const std::vector<std::filesystem::path> files = FilesIn(selection.Read(form)); !files.empty()) return files;
    return {};
}

std::optional<FilesToPaste> TakeFiles() {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        if (Own().IsHeld()) return std::nullopt;
        FilesToPaste taken = Own().files;
        if (taken.isCut) Own().files = {}, ++Own().version;
        return taken;
    }
    Selection selection;
    const std::string list = selection.Read(kGnomeFiles);
    FilesToPaste taken{FilesIn(list), list.starts_with("cut\n")};
    if (taken.files.empty()) taken = {FilesIn(selection.Read(kFiles)), selection.Read(kKdeCut).starts_with('1')};
    if (selection.IsSilent()) return std::nullopt;
    if (taken.files.empty()) return FilesToPaste();
    if (taken.isCut && !selection.Empty()) return std::nullopt;
    return taken;
}

bool GiveFiles(const std::vector<std::filesystem::path>& files, bool isCut, void*) {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        if (Own().IsHeld()) return false;
        Own().files = {files, isCut}, ++Own().version;
        Own().png.clear();
        return true;
    }
    std::string gnome = isCut ? "cut" : "copy", list;
    for (const std::filesystem::path& file : files) {
        const std::string address = AddressOf(file);
        gnome += '\n' + address, list += address + "\r\n";
    }
    return Giver::Get().Give({{kGnomeFiles, gnome}, {kFiles, list}, {kKdeCut, isCut ? "1" : "0"}});
}

unsigned long ClipboardVersion() {
    if (!Own().isUsed) return Giver::Get().Version();
    const std::scoped_lock lock(Own().mutex);
    return Own().version;
}

std::vector<unsigned char> ClipboardPicture() {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        return Own().png;
    }
    const std::string data = Selection().Read(kPicture);
    return {data.begin(), data.end()};
}

void PictureToCopy::Free::operator()(void* memory) const { delete &PngIn(memory); }

/// All programs of Linux take a PNG, so there is no second way.
PictureToCopy::PictureToCopy(const std::vector<unsigned char>& rgba, int width, int height, const std::vector<unsigned char>& png) {
    if (width <= 0 || height <= 0 || rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4) return;
    std::vector<unsigned char> file = png.empty() ? PngOf({width, height, rgba}) : png;
    if (!file.empty()) m_bitmap.reset(new std::vector<unsigned char>(std::move(file)));
}

bool PictureToCopy::Give(void*) {
    if (IsEmpty()) return false;
    const std::vector<unsigned char>& png = PngIn(m_bitmap.get());
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        Own().png = png, Own().files = {}, ++Own().version;
    } else if (!Giver::Get().Give({{kPicture, std::string(png.begin(), png.end())}})) {
        return false;
    }
    m_bitmap.reset();
    return true;
}

void KeepClipboardApart() { Own().isUsed = true; }

void HoldClipboard(int milliseconds) {
    const std::scoped_lock lock(Own().mutex);
    Own().heldUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
}

} // namespace next
