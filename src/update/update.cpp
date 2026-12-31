#include "update/update.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include <algorithm>
#include <charconv>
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
constexpr std::string_view kEmpty = "--empty";
constexpr const char* kBuildFolder = "zig-out/bin";
constexpr ULONGLONG kLongestStart = 10000; // milliseconds
constexpr DWORD kLongestTurn = 5000, kBetweenLooks = 20; // milliseconds
constexpr ULONGLONG kLongestRead = 2000; // milliseconds that somebody reads an entry, which is short, but not on a full computer
/// Clocks of Windows for files and for processes can differ by a moment. In its unit, 100 nanoseconds.
constexpr uint64_t kClocksDiffer = 20'000'000;
/// Two clicks on the icon, or windows that start together, do not ask for one more window. In the same unit, so 5 seconds.
constexpr uint64_t kJustOpened = 50'000'000;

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
    fs::path file = {};
    unsigned long process = 0;
    /// Empty when the window has no folder.
    fs::path folder = {};
    /// Of a window without a folder.
    int number = 1;
    uint64_t written = 0;
};

/// The text of an entry. The first window without a folder has none, as in the versions that had only one.
std::string TextOf(const fs::path& folder, int number) {
    if (!folder.empty()) return PathText(folder);
    return number == 1 ? "" : EmptyArgument(number);
}

uint64_t TimeOf(const FILETIME& time) { return static_cast<uint64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime; }

/// The entries of all the windows, the newest first.
std::vector<Entry> EntriesOf(const fs::path& folder) {
    std::vector<Entry> entries;
    std::error_code problem;
    for (const fs::directory_entry& each : fs::directory_iterator(folder, problem)) {
        const std::string name = PathText(each.path().filename());
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (name.find_first_not_of("0123456789") != std::string::npos || !GetFileAttributesExW(each.path().c_str(), GetFileExInfoStandard, &data)) continue; // half written, or gone
        const std::string text = ReadFile(each.path());
        const int number = EmptyNumber(text);
        entries.push_back({each.path(), std::strtoul(name.c_str(), nullptr, 10), number ? fs::path() : PathFrom(text), std::max(number, 1), TimeOf(data.ftLastWriteTime)});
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

bool IsJustOpened(const Entry& entry) {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    return TimeOf(now) < entry.written + kJustOpened;
}

/// The same folder, or the same number for windows without one: they have the same session.
bool IsSame(const Entry& one, const Entry& other) {
    std::error_code isGone;
    if (one.folder.empty() || other.folder.empty()) return one.folder.empty() && other.folder.empty() && one.number == other.number;
    return fs::equivalent(one.folder, other.folder, isGone);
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

    /// Opens the window of an entry again. Returns its process, 0 when it did not start.
    unsigned long Open(const Entry& entry, std::vector<std::string> arguments) {
        const std::string name = std::format("NextEditorReady-{}-{}", OwnId(), m_all.size());
        const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, PathFrom(name).c_str());
        arguments.insert(arguments.end(), {"--ready", name, entry.folder.empty() ? EmptyArgument(entry.number) : PathText(entry.folder)});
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

std::string EmptyArgument(int number) { return number == 1 ? std::string(kEmpty) : std::format("{}={}", kEmpty, number); }

int EmptyNumber(std::string_view argument) {
    if (!argument.starts_with(kEmpty)) return 0;
    argument.remove_prefix(kEmpty.size());
    if (argument.empty()) return 1;
    int number = 0;
    const char* end = argument.data() + argument.size();
    if (argument.front() != '=' || std::from_chars(argument.data() + 1, end, number).ptr != end) return 0;
    return std::max(number, 0);
}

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
    m_number = start.number, m_opened = TextOf(folder, m_number);
    if (m_store.empty()) return true;
    const fs::path all = m_store / kWindowsFolder;
    std::error_code problem;
    for (unsigned long hung = 0;;) { // a process that has the folder, and never shows its window
        Returning returning;
        std::optional<Entry> owner;
        m_number = start.number, m_isNew = start.isNew && folder.empty(), m_wasCutOff = false;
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
            const auto isOpen = [&](const Entry& entry) { return std::ranges::any_of(open, [&](const Entry& other) { return IsSame(other, entry); }); };
            const auto answers = [&](const Entry& entry) { return entry.process != hung; };
            bool isCutOff = false;
            if (start.isAnyFolder) {
                if (const auto last = std::ranges::find_if(left, [&](const Entry& entry) { return !isGone(entry) && !isOpen(entry); }); last != left.end()) {
                    folder = last->folder, m_number = last->number, isCutOff = true;
                } else if (const auto newest = std::ranges::find_if(open, answers); newest != open.end()) {
                    // The person started the editor again and named no folder, so it is for another window.
                    if (IsJustOpened(*newest)) owner = *newest;
                    else folder.clear(), m_isNew = true;
                }
            }
            if (start.isOnly && !isCutOff && !owner && !folder.empty())
                if (const auto found = std::ranges::find_if(open, [&](const Entry& entry) { return answers(entry) && IsSame(entry, {.folder = folder}); }); found != open.end()) owner = *found;
            if (!owner && folder.empty()) {
                const auto isTaken = [&](int number) { return std::ranges::any_of(open, [&](const Entry& entry) { return answers(entry) && IsSame(entry, {.number = number}); }); };
                if (isTaken(m_number)) m_isNew = true;
                if (m_isNew)
                    for (m_number = 1; isTaken(m_number);) ++m_number;
            }
            const Entry own{.file = all / std::to_string(OwnId()), .process = OwnId(), .folder = folder, .number = m_number};
            if (!owner) {
                m_file = own.file, m_opened = TextOf(folder, m_number);
                WriteWhole(m_file, m_opened);
                open.push_back(own);
            }
            for (const Entry& entry : left) {
                const bool isOwn = !owner && IsSame(entry, own);
                if (isOwn) m_wasCutOff = true, m_isNew = false; // it was killed, so all of it comes back
                if (!isOwn && !start.isOfPerson) continue; // it waits for a window that a person opens
                if (!isGone(entry) && !isOpen(entry)) {
                    // The new process has its entry before the old one goes away, so that it comes back even if this one is killed now.
                    const unsigned long process = returning.Open(entry, start.carried);
                    if (!process) continue;
                    const fs::path file = all / std::to_string(process);
                    WriteWhole(file, TextOf(entry.folder, entry.number));
                    open.push_back({file, process, entry.folder, entry.number});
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

void Updates::Open(const fs::path& store, std::vector<std::string> carried, std::string opened) {
    m_store = store;
    m_carried = std::move(carried);
    m_opened = std::move(opened);
}

void Updates::Update(double now) {
    if (now < m_nextLook) return;
    m_nextLook = now + kLookEvery;
    const fs::path app = AppFolder();
    const fs::path build = app.parent_path() / kBuildFolder;
    m_build = !app.empty() && IsAnotherBuild(build / OwnProgram().filename()) ? build : fs::path();
}

void Updates::RestartInto(App& app, const Source& source) {
    if (app.host.mayClose && !app.host.mayClose()) return; // the person has to decide first
    const fs::path own = OwnProgram(), folder = AppFolder();
    fs::path updater = own.parent_path() / kUpdater;
    std::vector<std::string> arguments{"--editor", std::to_string(OwnId())};
    if (!m_opened.empty()) arguments.insert(arguments.end(), {"--folder", m_opened});
    if (!m_store.empty()) arguments.insert(arguments.end(), {"--windows", PathText(m_store / kWindowsFolder)});
    if (app.host.IsHidden()) arguments.insert(arguments.end(), {"--quiet", "yes"});
    for (const std::string& argument : m_carried) arguments.insert(arguments.end(), {"--with", argument});
    if (folder.empty()) {
        arguments.insert(arguments.end(), {"--program", PathText(own)});
    } else {
        // It runs from outside of the folder that it moves.
        std::error_code problem;
        const fs::path place = (source.installer.empty() ? folder : source.keep) / kUpdater; // the installer changes the one of the editor too
        fs::copy_file(updater, place, fs::copy_options::overwrite_existing, problem);
        if (problem) return app.Notify(LogLevel::Error, "Update", "The updater could not be copied: " + problem.message());
        updater = place;
        arguments.insert(arguments.end(), {"--app", PathText(folder)});
        if (!source.build.empty()) arguments.insert(arguments.end(), {"--from", PathText(source.build)});
        if (!source.installer.empty()) arguments.insert(arguments.end(), {"--msi", PathText(source.installer), "--keep", PathText(source.keep / "before")});
        if (!source.keep.empty()) arguments.insert(arguments.end(), {"--release", PathText(source.keep)});
    }
    if (!OpenProgram(updater, arguments)) return app.Notify(LogLevel::Error, "Update", PathText(updater) + " could not be started");
    app.link.leaves = !source.build.empty() || !source.installer.empty() ? "update" : "restart";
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
