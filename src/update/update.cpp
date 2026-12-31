#include "update/update.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <functional>
#include <optional>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kLookEvery = 2;
/// A build that was written just now may not have all of its files yet.
constexpr std::chrono::seconds kSettled{2};
constexpr const char* kUpdater = "nextupdate.exe";
constexpr const char* kBuildFolder = "zig-out/bin";
constexpr ULONGLONG kLongestStart = 10000; // milliseconds
constexpr DWORD kLongestTurn = 5000, kBetweenLooks = 20; // milliseconds
constexpr ULONGLONG kLongestRead = 2000; // milliseconds that somebody reads an entry, which is short, but not on a full computer
/// Clocks of Windows for files and for processes can differ by a moment. In its unit, 100 nanoseconds.
constexpr uint64_t kClocksDiffer = 20'000'000;

/// Copies keep the time of the file, so another time is another build.
bool IsAnotherBuild(const fs::path& program) {
    std::error_code problem;
    const fs::file_time_type time = fs::last_write_time(program, problem);
    if (problem || fs::file_time_type::clock::now() - time < kSettled) return false;
    return time > fs::last_write_time(OwnProgram(), problem);
}

/// The window of an editor, visible or not. Null when the process ended, also when Windows gave its number to another program.
HWND WindowOf(unsigned long process) {
    for (HWND window = nullptr; (window = FindWindowExW(nullptr, window, L"NextEditor", nullptr));) {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == process) return window;
    }
    return nullptr;
}

/// What a window wrote about itself.
struct Entry {
    fs::path file;
    unsigned long process = 0;
    /// Empty when the window has no folder.
    fs::path folder;
    uint64_t written = 0;
};

uint64_t TimeOf(const FILETIME& time) { return static_cast<uint64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime; }

/// The entries of all the windows, the newest first.
std::vector<Entry> EntriesOf(const fs::path& folder) {
    std::vector<Entry> entries;
    std::error_code problem;
    for (const fs::directory_entry& each : fs::directory_iterator(folder, problem)) {
        const std::string name = PathText(each.path().filename());
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (name.find_first_not_of("0123456789") != std::string::npos || !GetFileAttributesExW(each.path().c_str(), GetFileExInfoStandard, &data)) continue; // half written, or gone
        entries.push_back({each.path(), std::strtoul(name.c_str(), nullptr, 10), PathFrom(ReadFile(each.path())), TimeOf(data.ftLastWriteTime)});
    }
    std::ranges::sort(entries, std::greater(), &Entry::written);
    return entries;
}

/// Windows does not delete a file while somebody reads it, such as another window that opens or an antivirus. An entry that stayed
/// would open a window again that the person closed.
void RemoveEntry(const fs::path& file) {
    std::error_code problem;
    for (const ULONGLONG giveUp = GetTickCount64() + kLongestRead; fs::remove(file, problem), problem && GetTickCount64() < giveUp;) Sleep(kBetweenLooks);
}

/// Returns if the window that wrote the entry is still there. Windows gives the number of a process that ended to another program,
/// and to another editor too, which began after the entry. One that was ended has its exit code at once, but on a full computer it
/// can take seconds until Windows took its memory away and says that it is gone.
bool IsThere(const Entry& entry) {
    const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.process);
    if (!process) return false;
    wchar_t program[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    DWORD code = 0;
    FILETIME began{}, other{};
    const bool isThere = WaitForSingleObject(process, 0) == WAIT_TIMEOUT && GetExitCodeProcess(process, &code) && code == STILL_ACTIVE && GetProcessTimes(process, &began, &other, &other, &other) && TimeOf(began) <= entry.written + kClocksDiffer &&
                         QueryFullProcessImageNameW(process, 0, program, &size) && _wcsicmp(fs::path(program).filename().c_str(), OwnProgram().filename().c_str()) == 0;
    CloseHandle(process);
    return isThere;
}

bool IsSameFolder(const fs::path& one, const fs::path& other) {
    std::error_code isGone;
    return one.empty() || other.empty() ? one.empty() && other.empty() : fs::equivalent(one, other, isGone);
}

/// Returns if the window is in front now.
bool BringForward(HWND window) {
    if (!window || !IsWindowVisible(window)) return false;
    if (IsIconic(window)) ShowWindow(window, SW_RESTORE);
    return SetForegroundWindow(window) != FALSE;
}

/// Brings the window of another process to the front, also when it is only about to appear. False when it closes, or never comes.
bool ShowWindowOf(const Entry& entry, bool isHidden) {
    for (const ULONGLONG giveUp = GetTickCount64() + kLongestStart; IsThere(entry) && GetTickCount64() < giveUp; Sleep(kBetweenLooks)) {
        const HWND window = WindowOf(entry.process);
        if (!window || !(isHidden || IsWindowVisible(window))) continue;
        BringForward(window);
        return true;
    }
    return false;
}

/// Windows that open again, each one a process that says when it is on the screen.
class Returning {
public:
    Returning() = default;
    Returning(const Returning&) = delete;
    Returning& operator=(const Returning&) = delete;
    ~Returning() {
        for (const Each& each : m_all) CloseHandle(each.ready), CloseHandle(each.process);
    }

    /// Opens a folder in a window. Returns its process, 0 when it did not start.
    unsigned long Open(const fs::path& folder, std::vector<std::string> arguments) {
        const std::string name = std::format("NextEditorReady-{}-{}", OwnId(), m_all.size());
        const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, PathFrom(name).c_str());
        arguments.insert(arguments.end(), {"--ready", name, folder.empty() ? "--empty" : PathText(folder)});
        // Its folder is not the one of the program, which would then be locked for the next update.
        const HANDLE process = OpenApart(OwnProgram(), arguments, OwnProgram().root_path());
        if (!process) return CloseHandle(ready), 0;
        m_all.push_back({ready, process});
        return GetProcessId(process);
    }

    /// Until each one is on the screen or ended, but not for ever.
    void Wait() const {
        const ULONGLONG giveUp = GetTickCount64() + kLongestStart;
        for (const Each& each : m_all) {
            const HANDLE both[] = {each.ready, each.process};
            const ULONGLONG now = GetTickCount64();
            WaitForMultipleObjects(2, both, FALSE, now < giveUp ? static_cast<DWORD>(giveUp - now) : 0);
        }
    }

private:
    struct Each {
        HANDLE ready = nullptr;
        HANDLE process = nullptr;
    };
    std::vector<Each> m_all;
};

} // namespace

fs::path AppFolder() {
    const fs::path own = OwnProgram().parent_path();
    return own.filename() == kCurrentFolder ? own.parent_path() : fs::path();
}

bool OpenInstalled(const std::vector<std::string>& arguments) {
    const fs::path own = OwnProgram(), folder = own.parent_path().parent_path().parent_path(), program = folder / kAppFolder / kCurrentFolder / own.filename();
    std::error_code problem;
    if (!fs::equivalent(folder / kBuildFolder, own.parent_path(), problem) || !fs::is_regular_file(program, problem)) return false;
    const HANDLE process = OpenApart(program, arguments, {});
    if (!process) return false;
    AllowSetForegroundWindow(GetProcessId(process));
    CloseHandle(process);
    return true;
}

void LeaveCurrentFolder() {
    const fs::path app = AppFolder();
    std::error_code problem;
    for (fs::path folder = fs::current_path(problem); !app.empty() && folder.has_relative_path(); folder = folder.parent_path())
        if (fs::equivalent(folder, app / kCurrentFolder, problem)) return fs::current_path(app.parent_path(), problem);
}

WindowEntry::~WindowEntry() {
    if (!m_file.empty() && !m_isKept) RemoveEntry(m_file);
}

bool WindowEntry::Take(fs::path& folder, const Start& start) {
    if (m_store.empty()) return true;
    const fs::path all = m_store / kWindowsFolder;
    std::error_code problem;
    for (unsigned long hung = 0;;) { // a process that has the folder, and never shows its window
        Returning returning;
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
                if (std::ranges::none_of(open, [&](const Entry& other) { return other.file == entry.file; })) RemoveEntry(entry.file); // Windows may give its number again just now
            }
        }
        returning.Wait();
        if (!owner) return true;
        if (ShowWindowOf(*owner, start.isHidden)) return false;
        hung = owner->process;
    }
}

void ForgetWindow(const fs::path& store, unsigned long process) {
    RemoveEntry(store / kWindowsFolder / std::to_string(process));
}

bool ShowOwnWindow() { return BringForward(WindowOf(OwnId())); }

unsigned long ProcessInFront() {
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process;
}

void Updates::Open(const fs::path& store, std::vector<std::string> carried) {
    m_store = store;
    m_carried = std::move(carried);
}

void Updates::Update(double now) {
    if (now < m_nextLook) return;
    m_nextLook = now + kLookEvery;
    const fs::path app = AppFolder();
    const fs::path build = app.parent_path() / kBuildFolder;
    m_build = !app.empty() && IsAnotherBuild(build / OwnProgram().filename()) ? build : fs::path();
}

void Updates::Restart(App& app) {
    if (app.host.mayClose && !app.host.mayClose()) return; // the person has to decide first
    const fs::path own = OwnProgram(), folder = AppFolder();
    fs::path updater = own.parent_path() / kUpdater;
    std::vector<std::string> arguments{"--editor", std::to_string(OwnId())};
    if (app.HasFolder()) arguments.insert(arguments.end(), {"--folder", PathText(app.folder)});
    if (!m_store.empty()) arguments.insert(arguments.end(), {"--windows", PathText(m_store / kWindowsFolder)});
    if (app.host.IsHidden()) arguments.insert(arguments.end(), {"--quiet", "yes"});
    for (const std::string& argument : m_carried) arguments.insert(arguments.end(), {"--with", argument});
    if (folder.empty()) {
        arguments.insert(arguments.end(), {"--program", PathText(own)});
    } else {
        // It runs from outside of the folder that it moves.
        std::error_code problem;
        fs::copy_file(updater, folder / kUpdater, fs::copy_options::overwrite_existing, problem);
        if (problem) return app.Notify(LogLevel::Error, "Update", "The updater could not be copied: " + problem.message());
        updater = folder / kUpdater;
        arguments.insert(arguments.end(), {"--app", PathText(folder)});
        if (HasNew()) arguments.insert(arguments.end(), {"--from", PathText(m_build)});
    }
    if (!OpenProgram(updater, arguments)) return app.Notify(LogLevel::Error, "Update", PathText(updater) + " could not be started");
    app.link.leaves = HasNew() ? "update" : "restart";
    app.host.reopens = true;
    app.remote.CloseSoon(); // the agent that asked gets its answer first
}

void SayReady(const std::string& name) {
    const HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, PathFrom(name).c_str());
    if (!ready) return;
    SetEvent(ready);
    CloseHandle(ready);
}

} // namespace next
