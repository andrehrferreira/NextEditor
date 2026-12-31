#include "update/update.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "platform/procfs_linux.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
// Last, because X11 defines words such as None and Status.
#include <X11/Xatom.h>
#include <X11/Xlib.h>

namespace next {
namespace {

namespace fs = std::filesystem;

/// There is no updater on Linux: a new build comes with scripts/install_linux.sh, and the editor only restarts into it.

constexpr std::chrono::seconds kLongestStart{10};
constexpr unsigned long kLongestTurn = 5000; // milliseconds
constexpr std::chrono::milliseconds kBetweenLooks{20};
/// Linux counts the start of the computer in whole seconds, and that of a process in ticks, so the two can differ by a moment.
constexpr double kClocksDiffer = 2;
/// Start of the name of the file that a window deletes when it is on the screen.
constexpr const char* kReady = "ready-";
/// Waits for the editor that restarts to end, and then becomes the new one. The process comes first, then the program and what it
/// gets, each as an argument of its own, so that no text of them is read by the shell. It gives up after a minute.
constexpr const char* kAfterEnd = R"(
old=$1; shift
tries=0
while [ -e "/proc/$old" ] && ! grep -q '^State:[[:space:]]*Z' "/proc/$old/status" 2>/dev/null; do
    tries=$((tries + 1))
    [ "$tries" -gt 600 ] && exit 1
    sleep 0.1
done
exec "$@"
)";

/// This program as it started. An install moves its folder away, and then Linux names it where it was moved to.
fs::path g_program;

// ─── The processes ──────────────────────────────────────────────────────────

/// What a window wrote about itself.
struct Entry {
    fs::path file;
    unsigned long process = 0;
    /// Empty when the window has no folder.
    fs::path folder;
    /// Seconds since 1970.
    double written = 0;
};

/// The line of /proc/<process>/stat after the name, which can have spaces and brackets. Empty when there is no such process.
std::vector<std::string> StatOf(unsigned long process) {
    std::ifstream file(std::format("/proc/{}/stat", process));
    std::string line;
    if (!std::getline(file, line) || line.rfind(')') == std::string::npos) return {};
    std::istringstream words(line.substr(line.rfind(')') + 1));
    std::vector<std::string> fields;
    for (std::string word; words >> word;) fields.push_back(std::move(word));
    return fields;
}

bool IsRunning(unsigned long process) {
    const std::vector<std::string> fields = StatOf(process);
    return !fields.empty() && fields.front() != "Z";
}

/// Seconds since 1970 when the process began, 0 when it is not known.
double BeganAt(unsigned long process) {
    constexpr size_t kStartTime = 19; // the field 22 of the file, counted from the state, which is the third
    const std::vector<std::string> fields = StatOf(process);
    std::ifstream file("/proc/stat");
    double boot = 0;
    for (std::string line; std::getline(file, line);)
        if (line.starts_with("btime ")) boot = std::atof(line.c_str() + 6);
    if (fields.size() <= kStartTime || !boot) return 0;
    return boot + std::atof(fields[kStartTime].c_str()) / static_cast<double>(sysconf(_SC_CLK_TCK));
}

/// Returns if the window that wrote the entry is still there. Linux gives the number of a process that ended to another program,
/// and to another editor too, which began after the entry.
bool IsThere(const Entry& entry) {
    const double began = BeganAt(entry.process);
    return IsRunning(entry.process) && began && began <= entry.written + kClocksDiffer && ExeOf(static_cast<pid_t>(entry.process)).filename() == OwnProgram().filename();
}

/// The entries of all the windows, the newest first.
std::vector<Entry> EntriesOf(const fs::path& folder) {
    std::vector<Entry> entries;
    std::error_code problem;
    for (const fs::directory_entry& each : fs::directory_iterator(folder, problem)) {
        const std::string name = PathText(each.path().filename());
        struct stat data{};
        if (name.find_first_not_of("0123456789") != std::string::npos || stat(each.path().c_str(), &data) != 0) continue; // half written, or gone
        const double written = static_cast<double>(data.st_mtim.tv_sec) + static_cast<double>(data.st_mtim.tv_nsec) / 1e9;
        entries.push_back({each.path(), std::strtoul(name.c_str(), nullptr, 10), PathFrom(ReadFile(each.path())), written});
    }
    std::ranges::sort(entries, std::greater(), &Entry::written);
    return entries;
}

bool IsSameFolder(const fs::path& one, const fs::path& other) {
    std::error_code isGone;
    return one.empty() || other.empty() ? one.empty() && other.empty() : fs::equivalent(one, other, isGone);
}

// ─── The windows of the screen ──────────────────────────────────────────────

/// Another program can close its window while its properties are read, which is not an error of the editor.
int IgnoreError(Display*, XErrorEvent*) { return 0; }

/// The screen for one look, apart from the one of the window of the editor.
class Screen11 {
public:
    Screen11() : m_display(XOpenDisplay(nullptr)) {
        if (m_display) m_before = XSetErrorHandler(IgnoreError);
    }
    ~Screen11() {
        if (!m_display) return;
        XSync(m_display, False);
        XSetErrorHandler(m_before);
        XCloseDisplay(m_display);
    }
    Screen11(const Screen11&) = delete;
    Screen11& operator=(const Screen11&) = delete;

    /// A property of numbers or windows, empty when the window has none.
    std::vector<unsigned long> Numbers(Window window, const char* name) const {
        Atom type = 0;
        int format = 0;
        unsigned long count = 0, left = 0;
        unsigned char* data = nullptr;
        std::vector<unsigned long> numbers;
        if (XGetWindowProperty(m_display, window, XInternAtom(m_display, name, False), 0, 1 << 16, False, AnyPropertyType, &type, &format, &count, &left, &data) != Success) return numbers;
        if (data && format == 32) numbers.assign(reinterpret_cast<unsigned long*>(data), reinterpret_cast<unsigned long*>(data) + count);
        if (data) XFree(data);
        return numbers;
    }

    unsigned long ProcessOf(Window window) const {
        const std::vector<unsigned long> process = Numbers(window, "_NET_WM_PID");
        return process.empty() ? 0 : process.front();
    }

    /// The window of a process that can be seen, or be taken from the bar. 0 when it has none.
    Window WindowOf(unsigned long process) const {
        if (!m_display) return 0;
        for (const unsigned long window : Numbers(DefaultRootWindow(m_display), "_NET_CLIENT_LIST"))
            if (ProcessOf(window) == process) return window;
        return 0;
    }

    unsigned long ProcessInFront() const {
        if (!m_display) return 0;
        const std::vector<unsigned long> active = Numbers(DefaultRootWindow(m_display), "_NET_ACTIVE_WINDOW");
        return active.empty() || !active.front() ? 0 : ProcessOf(active.front());
    }

    /// Asks the desktop, as a list of windows does, which also takes it from the bar.
    bool BringForward(Window window) const {
        if (!window) return false;
        XEvent event{};
        event.xclient.type = ClientMessage;
        event.xclient.window = window;
        event.xclient.message_type = XInternAtom(m_display, "_NET_ACTIVE_WINDOW", False);
        event.xclient.format = 32;
        event.xclient.data.l[0] = 2;
        return XSendEvent(m_display, DefaultRootWindow(m_display), False, SubstructureNotifyMask | SubstructureRedirectMask, &event) != 0;
    }

private:
    Display* m_display;
    XErrorHandler m_before = nullptr;
};

/// Brings the window of another process to the front, also when it is only about to appear. False when it closes, or never comes.
bool ShowWindowOf(const Entry& entry, bool isHidden) {
    for (const auto giveUp = std::chrono::steady_clock::now() + kLongestStart; IsThere(entry) && std::chrono::steady_clock::now() < giveUp; std::this_thread::sleep_for(kBetweenLooks)) {
        if (isHidden) return true; // in a check there is no window to show
        const Screen11 screen;
        if (screen.BringForward(screen.WindowOf(entry.process))) return true;
    }
    return false;
}

/// Windows that open again, each one a process that deletes a file when it is on the screen.
class Returning {
public:
    explicit Returning(fs::path folder) : m_folder(std::move(folder)) {}
    Returning(const Returning&) = delete;
    Returning& operator=(const Returning&) = delete;
    ~Returning() {
        std::error_code problem;
        for (const Each& each : m_all) fs::remove(each.ready, problem);
    }

    /// Opens a folder in a window. Returns its process, 0 when it did not start.
    unsigned long Open(const fs::path& folder, std::vector<std::string> arguments) {
        const fs::path ready = m_folder / std::format("{}{}-{}", kReady, OwnId(), m_all.size());
        if (!WriteWhole(ready, "").empty()) return 0;
        arguments.insert(arguments.end(), {"--ready", PathText(ready), folder.empty() ? "--empty" : PathText(folder)});
        const auto process = static_cast<unsigned long>(reinterpret_cast<intptr_t>(OpenApart(OwnProgram(), arguments, OwnProgram().root_path())));
        m_all.push_back({ready, process}); // also when it did not start, so that its file goes away
        return process;
    }

    /// Until each one is on the screen or ended, but not for ever.
    void Wait() const {
        const auto giveUp = std::chrono::steady_clock::now() + kLongestStart;
        std::error_code problem;
        for (const Each& each : m_all)
            while (fs::exists(each.ready, problem) && IsRunning(each.process) && std::chrono::steady_clock::now() < giveUp) std::this_thread::sleep_for(kBetweenLooks);
    }

private:
    struct Each {
        fs::path ready;
        unsigned long process = 0;
    };
    fs::path m_folder;
    std::vector<Each> m_all;
};

} // namespace

fs::path AppFolder() { return {}; }
bool OpenInstalled(const std::vector<std::string>&) { return false; }
void LeaveCurrentFolder() {} // Linux moves a folder that a program is in

WindowEntry::~WindowEntry() {
    std::error_code problem;
    if (!m_file.empty() && !m_isKept) fs::remove(m_file, problem);
}

bool WindowEntry::Take(fs::path& folder, const Start& start) {
    if (m_store.empty()) return true;
    const fs::path all = m_store / kWindowsFolder;
    std::error_code problem;
    for (unsigned long hung = 0;;) { // a process that has the folder, and never shows its window
        Returning returning(all);
        std::optional<Entry> owner;
        {
            // One window at a time looks at the entries and writes them, so that two that start together never open a folder twice.
            const FileTurn turn(all, kLongestTurn);
            std::vector<Entry> open, left;
            for (Entry& entry : EntriesOf(all)) {
                const bool isThere = IsThere(entry);
                if (isThere && entry.process == OwnId()) continue; // the window that brought this one back wrote it
                (isThere ? open : left).push_back(std::move(entry));
            }
            const auto isGone = [&](const Entry& entry) { return !entry.folder.empty() && !fs::is_directory(entry.folder, problem); };
            const auto isOpen = [&](const Entry& entry) { return std::ranges::any_of(open, [&](const Entry& other) { return IsSameFolder(other.folder, entry.folder); }); };
            if (start.isAnyFolder)
                if (const auto last = std::ranges::find_if(left, [&](const Entry& entry) { return !isGone(entry) && !isOpen(entry); }); last != left.end()) folder = last->folder;
            if (start.isOnly && !folder.empty())
                if (const auto found = std::ranges::find_if(open, [&](const Entry& entry) { return entry.process != hung && IsSameFolder(entry.folder, folder); }); found != open.end()) owner = *found;
            if (!owner) {
                m_file = all / std::to_string(OwnId());
                WriteWhole(m_file, PathText(folder));
                open.push_back({m_file, OwnId(), folder, 0});
            }
            for (const Entry& entry : left) {
                const bool isOwn = !owner && IsSameFolder(entry.folder, folder);
                if (isOwn) m_wasCutOff = true;
                if (!isOwn && !start.isOfPerson) continue; // it waits for a window that a person opens
                if (!isGone(entry) && !isOpen(entry)) {
                    // The new process has its entry before the old one goes away, so that it comes back even if this one is killed now.
                    const unsigned long process = returning.Open(entry.folder, start.carried);
                    if (!process) continue;
                    const fs::path file = all / std::to_string(process);
                    WriteWhole(file, PathText(entry.folder));
                    open.push_back({file, process, entry.folder, 0});
                }
                if (std::ranges::none_of(open, [&](const Entry& other) { return other.file == entry.file; })) fs::remove(entry.file, problem); // Linux may give its number again just now
            }
        }
        returning.Wait();
        if (!owner) return true;
        if (ShowWindowOf(*owner, start.isHidden)) return false;
        hung = owner->process;
    }
}

void ForgetWindow(const fs::path& store, unsigned long process) {
    std::error_code problem;
    fs::remove(store / kWindowsFolder / std::to_string(process), problem);
}

bool ShowOwnWindow() {
    const Screen11 screen;
    return screen.BringForward(screen.WindowOf(OwnId()));
}

unsigned long ProcessInFront() { return Screen11().ProcessInFront(); }

void Updates::Open(const fs::path& store, std::vector<std::string> carried) {
    g_program = OwnProgram();
    m_store = store;
    m_carried = std::move(carried);
}

void Updates::Update(double now) { m_nextLook = now; } // there is no folder of builds to look at

void Updates::Restart(App& app) {
    if (app.host.mayClose && !app.host.mayClose()) return; // the person has to decide first
    std::vector<std::string> arguments = {"-c", kAfterEnd, "sh", std::to_string(OwnId()), PathText(g_program)};
    arguments.insert(arguments.end(), m_carried.begin(), m_carried.end());
    // As a window that comes back, so that its agents go on.
    arguments.insert(arguments.end(), {"--ready", "restart", app.HasFolder() ? PathText(app.folder) : "--empty"});
    std::error_code problem;
    if (!fs::is_regular_file(g_program, problem)) return app.Notify(LogLevel::Error, "Update", PathText(g_program) + " is not there any more");
    if (!OpenProgram("/bin/sh", arguments)) return app.Notify(LogLevel::Error, "Update", "/bin/sh could not be started");
    app.link.leaves = "restart";
    app.host.reopens = true;
    app.remote.CloseSoon(); // the agent that asked gets its answer first
}

void SayReady(const std::string& name) {
    const fs::path file = PathFrom(name);
    if (file.parent_path().filename() != kWindowsFolder || !PathText(file.filename()).starts_with(kReady)) return;
    std::error_code problem;
    fs::remove(file, problem);
}

} // namespace next
