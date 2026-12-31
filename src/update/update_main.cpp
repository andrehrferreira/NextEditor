#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "update/update.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <optional>
#include <thread>
#include <vector>
#include <windows.h>

#include <shellapi.h>
#include <tlhelp32.h>

/// nextupdate.exe: waits until the editor closes, puts the new build in its place and opens it again. A build that does not
/// open is taken out, and the one before comes back. What is open comes back by itself, from the session of each folder.
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr Clock::duration kLongestClose = 30s, kLongestStart = 20s, kLongestLock = 5s, kBetweenLooks = 100ms;

struct Arguments {
    /// Folder of the editor in use, which has current/ and previous/ in it. Without it nothing is changed, only opened again.
    fs::path app;
    /// Folder with the new build. Empty opens the same one again.
    fs::path from;
    /// The MSI of a release, in the place of `from`, and the folder for a copy of the editor of before.
    fs::path msi;
    fs::path keep;
    /// The folder of the download. No window cleans it or downloads into it while this program runs.
    fs::path release;
    /// What installs the MSI. Another program only in a check.
    fs::path installer;
    /// The program to open when there is no `app`.
    fs::path program;
    /// The editor that asked, and the folder that is open in it.
    unsigned long editor = 0;
    std::string folder;
    /// Folder where each editor says what it has open.
    fs::path windows;
    /// Goes to every editor that opens again.
    std::vector<std::string> with;
    bool isQuiet = false;
};

Arguments Parse() {
    Arguments arguments;
    int count = 0;
    wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
    for (int i = 1; i + 1 < count; i += 2) {
        const std::wstring_view name = values[i];
        const fs::path value = values[i + 1];
        const std::u8string text = value.u8string();
        if (name == L"--app") arguments.app = value;
        else if (name == L"--from") arguments.from = value;
        else if (name == L"--msi") arguments.msi = value;
        else if (name == L"--keep") arguments.keep = value;
        else if (name == L"--installer") arguments.installer = value;
        else if (name == L"--release") arguments.release = value;
        else if (name == L"--program") arguments.program = value;
        else if (name == L"--editor") arguments.editor = std::wcstoul(values[i + 1], nullptr, 10);
        else if (name == L"--folder") arguments.folder = next::PathText(value);
        else if (name == L"--windows") arguments.windows = value;
        else if (name == L"--with") arguments.with.emplace_back(text.begin(), text.end());
        else if (name == L"--quiet") arguments.isQuiet = value == "yes";
    }
    LocalFree(values);
    if (count == 1) { // started by hand in the folder of a build: it installs that build
        arguments.from = next::OwnProgram().parent_path();
        arguments.app = arguments.from.parent_path().parent_path() / next::kAppFolder;
        if (const wchar_t* data = _wgetenv(L"APPDATA")) arguments.windows = fs::path(data) / "NextEditor" / next::kWindowsFolder;
    }
    return arguments;
}

std::string LastError() { return std::system_category().message(static_cast<int>(GetLastError())); }

/// Copies a folder. The files keep their time, which is how the editor tells one build from another.
std::string CopyFolder(const fs::path& from, const fs::path& to) {
    std::error_code problem;
    fs::create_directories(to, problem);
    for (auto entry = fs::recursive_directory_iterator(from, problem); !problem && entry != fs::recursive_directory_iterator(); entry.increment(problem)) {
        const fs::path target = to / entry->path().lexically_relative(from);
        if (entry->is_directory(problem)) fs::create_directories(target, problem);
        else if (!CopyFileW(entry->path().c_str(), target.c_str(), FALSE)) return next::PathText(entry->path()) + ": " + LastError();
    }
    return problem ? problem.message() : "";
}

/// The editors that run from this program.
std::vector<unsigned long> EditorsOf(const fs::path& program) {
    std::vector<unsigned long> found;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(list, &entry); more; more = Process32NextW(list, &entry)) {
        if (_wcsicmp(entry.szExeFile, program.filename().c_str()) != 0) continue;
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t path[32768];
        DWORD size = std::size(path);
        std::error_code problem;
        if (QueryFullProcessImageNameW(process, 0, path, &size) && fs::equivalent(path, program, problem)) found.push_back(entry.th32ProcessID);
        CloseHandle(process);
    }
    CloseHandle(list);
    return found;
}

/// A window of the editor, and the folder that is open in it.
struct Window {
    unsigned long editor = 0;
    std::string folder;
};

/// The other windows that run from this program. One that nobody can open again, such as the hidden editor of an agent, has no
/// entry and no folder here.
std::vector<Window> OthersOf(const Arguments& arguments, const fs::path& program) {
    std::vector<Window> others;
    for (const unsigned long editor : EditorsOf(program)) {
        const fs::path entry = arguments.windows / std::to_string(editor);
        if (editor != arguments.editor && !arguments.windows.empty() && fs::exists(entry)) others.push_back({editor, next::ReadFile(entry)});
    }
    return others;
}

/// Asks the windows of a process to close, as the button does, but without the question about the work, which goes on after.
void AskToClose(unsigned long process) {
    EnumWindows(
        [](HWND window, LPARAM wanted) -> BOOL {
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            wchar_t kind[32] = {};
            GetClassNameW(window, kind, static_cast<int>(std::size(kind)));
            if (owner == static_cast<DWORD>(wanted) && std::wstring_view(kind) == L"NextEditor") PostMessageW(window, WM_CLOSE, next::kClosesToReopen, 0);
            return TRUE;
        },
        static_cast<LPARAM>(process));
}

bool IsRunning(unsigned long id) {
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (!process) return false;
    const bool isRunning = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return isRunning;
}

template <typename Condition>
bool WaitUntil(Clock::duration longest, Condition condition) {
    const Clock::time_point end = Clock::now() + longest;
    while (!condition()) {
        if (Clock::now() > end) return false;
        std::this_thread::sleep_for(kBetweenLooks);
    }
    return true;
}

/// A file of the folder stays locked for a moment after its program ends.
std::string Move(const fs::path& from, const fs::path& to) {
    std::error_code problem;
    WaitUntil(kLongestLock, [&] { return fs::rename(from, to, problem), !problem; });
    return problem ? next::PathText(from) + " could not be moved: " + problem.message() : "";
}

/// Puts the build that is ready in next/ in place of the one in use, which goes to previous/.
std::string Swap(const fs::path& app) {
    std::error_code problem;
    const fs::path current = app / next::kCurrentFolder, previous = app / "previous", next = app / "next";
    if (fs::exists(current)) {
        fs::remove_all(previous, problem);
        if (problem) return next::PathText(previous) + " could not be removed: " + problem.message();
        if (const std::string failed = Move(current, previous); !failed.empty()) return failed;
    }
    const std::string failed = Move(next, current);
    if (!failed.empty() && fs::exists(previous)) fs::rename(previous, current, problem);
    return failed;
}

/// Lets Windows Installer put the new version in place. It puts the old one back by itself when it fails.
std::string Install(const Arguments& arguments) {
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const fs::path installer = arguments.installer.empty() ? fs::path(system) / "msiexec.exe" : arguments.installer;
    fs::path msi = arguments.msi;
    // Not CommandLineOf: msiexec does not read a switch that is in quotes, and ends with 1639, "invalid command line".
    std::wstring command = std::format(L"\"{}\" /i \"{}\" {} /norestart", installer.wstring(), msi.make_preferred().wstring(), arguments.isQuiet ? L"/qn" : L"/passive");
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(installer.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, installer.root_path().c_str(), &startup, &process)) return "Windows Installer did not start: " + LastError();
    WaitForSingleObject(process.hProcess, INFINITE); // to end it in the middle would leave half of an editor
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    const bool isDone = code == ERROR_SUCCESS || code == ERROR_SUCCESS_REBOOT_REQUIRED;
    return isDone ? "" : std::format("Windows Installer did not install the new version, and ended with the code {}", code);
}

/// Opens the editor in a folder and waits until it says that its window is ready. Returns why it is not.
std::string OpenAndWait(const fs::path& program, std::vector<std::string> arguments) {
    const std::string name = std::format("NextEditorReady-{}", GetCurrentProcessId());
    const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, next::PathFrom(name).c_str());
    arguments.insert(arguments.end(), {"--ready", name});
    std::wstring command = next::CommandLineOf(program, arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    // Its folder is not the one of the program, which would then be locked for the next update.
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, program.root_path().c_str(), &startup, &process)) {
        const std::string problem = "it did not start: " + LastError();
        CloseHandle(ready);
        return problem;
    }
    const HANDLE both[] = {ready, process.hProcess};
    const DWORD came = WaitForMultipleObjects(2, both, FALSE, static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(kLongestStart).count()));
    std::string problem;
    if (came == WAIT_OBJECT_0 + 1) {
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        problem = std::format("it closed at once with the code {}", code);
    } else if (came != WAIT_OBJECT_0) {
        problem = "its window did not open in time";
        TerminateProcess(process.hProcess, EXIT_FAILURE);
        WaitForSingleObject(process.hProcess, INFINITE);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(ready);
    return problem;
}

std::vector<std::string> ArgumentsFor(const Arguments& arguments, const std::string& folder, const std::string& problem) {
    std::vector<std::string> all = arguments.with;
    if (!problem.empty()) all.insert(all.end(), {"--update-problem", problem});
    all.push_back(folder.empty() ? "--empty" : folder);
    return all;
}

int Fail(const Arguments& arguments, const std::string& problem) {
    if (!arguments.isQuiet) MessageBoxW(nullptr, next::PathFrom("NextEditor could not be opened again: " + problem).c_str(), L"NextEditor", MB_ICONERROR);
    return EXIT_FAILURE;
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    const Arguments arguments = Parse();
    const fs::path program = arguments.app.empty() ? arguments.program : arguments.app / next::kCurrentFolder / "nexteditor.exe";
    if (program.empty()) return EXIT_FAILURE;

    // Asked first, because Windows ends some of them with the editor that asked, when that one opened them.
    const std::vector<Window> others = OthersOf(arguments, program);

    // The new build is copied before anything closes, so that the person waits only for the move.
    std::string problem;
    const bool hasNew = !arguments.app.empty() && (!arguments.from.empty() || !arguments.msi.empty());
    std::optional<next::FileTurn> turn;
    if (!arguments.release.empty()) turn.emplace(arguments.release, 5000);
    if (turn && !turn->IsMine()) {
        problem = "another window changes the download";
    } else if (hasNew && !arguments.msi.empty()) {
        if (const std::string wrong = CopyFolder(arguments.app / next::kCurrentFolder, arguments.keep); !wrong.empty()) problem = "the editor of now could not be kept: " + wrong;
    } else if (hasNew) {
        std::error_code failed;
        fs::remove_all(arguments.app / "next", failed);
        if (const std::string wrong = CopyFolder(arguments.from, arguments.app / "next"); !wrong.empty()) problem = "the new build could not be copied: " + wrong;
    }

    // Every window of this program has to close for the swap, and all of them come back.
    if (hasNew && problem.empty())
        for (const unsigned long editor : EditorsOf(program))
            if (editor != arguments.editor) AskToClose(editor);
    // A process that is ending has no program any more, so the list of them is not enough to know that a window is gone.
    const auto areOthersGone = [&] { return EditorsOf(program).empty() && std::ranges::none_of(others, IsRunning, &Window::editor); };
    const bool isClosed = WaitUntil(kLongestClose, [&] { return !(arguments.editor && IsRunning(arguments.editor)) && (!hasNew || !problem.empty() || areOthersGone()); });
    if (problem.empty() && !isClosed) problem = "a window of the editor did not close in time";

    const bool isSwapped = hasNew && problem.empty();
    if (isSwapped) problem = arguments.msi.empty() ? Swap(arguments.app) : Install(arguments);

    // The one that asked comes last, because the last one to open is in front of the others and has the keyboard.
    std::vector<std::string> folders;
    if (!areOthersGone()) std::this_thread::sleep_for(kBetweenLooks); // Windows may be ending one of them together with the one that asked
    for (const Window& other : others)
        if (!IsRunning(other.editor)) folders.push_back(other.folder);
    const bool isStillOpen = arguments.editor && IsRunning(arguments.editor); // with everything in it
    if (!isStillOpen && (arguments.editor || folders.empty())) folders.push_back(arguments.folder);
    // With --ready, which also tells an agent that was working to go on.
    const auto open = [&](size_t i) { return OpenAndWait(program, ArgumentsFor(arguments, folders[i], i + 1 == folders.size() ? problem : "")); };

    const fs::path before = arguments.msi.empty() ? arguments.app / "previous" : arguments.keep;
    std::string failed = folders.empty() ? "" : open(0);
    if (!failed.empty() && isSwapped && problem.empty() && fs::exists(before)) {
        problem = "The new build was taken out, because " + failed;
        std::error_code ignored;
        const fs::path current = arguments.app / next::kCurrentFolder, broken = arguments.app / "failed";
        fs::remove_all(broken, ignored);
        failed = Move(current, broken);
        if (failed.empty() && arguments.msi.empty()) failed = Move(before, current);
        else if (failed.empty()) failed = CopyFolder(before, current); // it can be on another disk
        if (failed.empty()) failed = open(0);
    }
    for (size_t i = 1; i < folders.size(); ++i)
        if (const std::string wrong = open(i); failed.empty()) failed = wrong;
    if (isStillOpen && failed.empty()) failed = problem;
    return failed.empty() ? EXIT_SUCCESS : Fail(arguments, failed);
}
