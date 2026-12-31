#include "platform/process.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <ranges>
#include <string_view>
#include <thread>
#include <windows.h>

namespace next {
namespace {

constexpr DWORD kPipeSize = 1 << 20;
constexpr std::size_t kMaxReadPerFrame = 1 << 18;
constexpr std::chrono::seconds kLongestFind(3);

/// What GiveVariables gives. Its thread can outlive the window, so both hold it.
struct Given {
    std::mutex mutex;
    std::condition_variable isFound;
    std::function<GivenVariables(const GivenVariables&)> find;
    GivenVariables found;
    /// Of the last look. What an earlier one finds after it counts no more.
    int turn = 0;
    bool isLooking = false;
    std::chrono::steady_clock::time_point patience;
};

const std::shared_ptr<Given>& GetGiven() {
    static const auto given = std::make_shared<Given>();
    return given;
}

/// To call with the mutex held.
void Look(const std::shared_ptr<Given>& given) {
    given->isLooking = true;
    given->patience = std::chrono::steady_clock::now() + kLongestFind;
    std::thread([given, turn = ++given->turn, find = given->find, before = given->found] {
        GivenVariables found = find(before);
        const std::scoped_lock lock(given->mutex);
        if (turn != given->turn) return;
        given->found = std::move(found);
        given->isLooking = false;
        given->isFound.notify_all();
    }).detach();
}

std::wstring Wide(std::string_view text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size);
    return result;
}

void Close(HANDLE& handle) {
    if (handle) CloseHandle(handle);
    handle = nullptr;
}

/// As the programs of Windows take it apart: a quote inside gets a backslash, and backslashes before a quote are doubled.
std::wstring Quoted(const std::wstring& argument) {
    std::wstring result = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t letter : argument) {
        if (letter == L'"') result.append(backslashes + 1, L'\\');
        backslashes = letter == L'\\' ? backslashes + 1 : 0;
        result += letter;
    }
    return result.append(backslashes, L'\\') + L"\"";
}

/// Every child belongs to this job, and Windows ends the job when its last handle closes: when the editor is gone.
HANDLE ChildrenJob() {
    static const HANDLE job = [] {
        const HANDLE created = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(created, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        return created;
    }();
    return job;
}

/// Pipe where only one end can be given to a child.
bool CreatePipeFor(HANDLE& read, HANDLE& write, bool childReads) {
    SECURITY_ATTRIBUTES security{sizeof security, nullptr, TRUE};
    if (!CreatePipe(&read, &write, &security, kPipeSize)) return false;
    return SetHandleInformation(childReads ? write : read, HANDLE_FLAG_INHERIT, 0);
}

/// Holds a process before the others while it is in use, and among them after that. Never in the economy of Windows, which
/// takes a window that is not in front and works for its agents all the same.
class Precedence {
public:
    void Keep(HANDLE process, bool isInUse) {
        const ULONGLONG now = GetTickCount64();
        if (isInUse == m_isHeld && now < m_again) return;
        m_isHeld = isInUse, m_again = now + kSaidAgain;
        SetPriorityClass(process, isInUse ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
        // A mask without a state turns the saving of energy off.
        PROCESS_POWER_THROTTLING_STATE saving{PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION, 0};
        SetProcessInformation(process, ProcessPowerThrottling, &saving, sizeof saving);
    }

private:
    static constexpr ULONGLONG kSaidAgain = 1000; // milliseconds
    ULONGLONG m_again = 0;
    bool m_isHeld = false;
};

/// Starts a program without a window, which waits until ResumeThread. It inherits only these ends of its pipes, not the ones
/// of its siblings. With a job it is in there from its first moment: an editor that ends between the start of a program and its
/// place in a job would leave it there for ever, waiting for a ResumeThread that never comes.
bool CreateHidden(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables, HANDLE input, HANDLE output, HANDLE errors,
                  PROCESS_INFORMATION& information, HANDLE job = nullptr) {
    constexpr DWORD_PTR kJobList = 0x0002000D; // PROC_THREAD_ATTRIBUTE_JOB_LIST, which not every set of headers has
    const DWORD attributes = job ? 2 : 1;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, attributes, 0, &size);
    std::vector<unsigned char> storage(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input;
    startup.StartupInfo.hStdOutput = output;
    startup.StartupInfo.hStdError = errors;
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    InitializeProcThreadAttributeList(startup.lpAttributeList, attributes, 0, &size);
    HANDLE inherited[] = {input, output, errors};
    const size_t count = errors == output ? 2 : 3; // Windows refuses the same one twice
    UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, count * sizeof(HANDLE), nullptr, nullptr);
    if (job) UpdateProcThreadAttribute(startup.lpAttributeList, 0, kJobList, &job, sizeof job, nullptr, nullptr);
    std::wstring command = CommandLineOf(program, arguments);
    std::wstring all = variables.empty() ? OwnVariables() : variables;
    const BOOL started = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                                        all.data(), folder.empty() ? nullptr : folder.c_str(), &startup.StartupInfo, &information);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    return started != FALSE;
}

/// Takes what is in a pipe now. Never waits.
bool Drain(HANDLE pipe, std::string& text) {
    bool hasMore = false;
    char block[8192];
    for (DWORD available = 0, read = 0; PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr) && available; hasMore = true) {
        if (!ReadFile(pipe, block, std::min<DWORD>(available, sizeof block), &read, nullptr)) break;
        text.append(block, read);
    }
    return hasMore;
}

} // namespace

std::filesystem::path FindProgram(const wchar_t* name) {
    std::wstring all(32767, L'\0'), folders;
    all.resize(GetEnvironmentVariableW(L"PATH", all.data(), static_cast<DWORD>(all.size())));
    for (const auto part : std::views::split(all, L';')) { // a folder such as "." is the current one again
        const std::wstring_view folder(part.begin(), part.end());
        if (std::filesystem::path(folder.starts_with(L'"') ? folder.substr(1) : folder).is_absolute()) folders.append(folder).push_back(L';');
    }
    wchar_t path[MAX_PATH] = {};
    const DWORD size = folders.empty() ? 0 : SearchPathW(folders.c_str(), name, nullptr, MAX_PATH, path, nullptr);
    return size && size < MAX_PATH ? std::filesystem::path(path) : std::filesystem::path();
}

std::wstring CommandLineOf(const std::filesystem::path& program, const std::vector<std::string>& arguments) {
    std::wstring command = L"\"" + program.wstring() + L"\"";
    for (const std::string& argument : arguments) command += L" " + Quoted(Wide(argument));
    return command;
}

void GiveVariables(std::function<GivenVariables(const GivenVariables&)> find) {
    const std::shared_ptr<Given>& given = GetGiven();
    const std::scoped_lock lock(given->mutex);
    given->find = std::move(find);
    given->found.clear();
    Look(given);
}

std::wstring OwnVariables() { return VariablesWith({}, {}); }

std::wstring VariablesWith(const std::vector<std::wstring>& without, const std::vector<std::wstring>& more) {
    const std::shared_ptr<Given>& given = GetGiven();
    std::unique_lock lock(given->mutex);
    if (!given->isLooking && !given->found.empty()) Look(given);
    const bool isKnown = given->isFound.wait_until(lock, auto(given->patience), [&] { return !given->isLooking; });
    const GivenVariables found = isKnown ? given->found : GivenVariables();
    lock.unlock();
    std::wstring all;
    wchar_t* const own = GetEnvironmentStringsW();
    for (const wchar_t* each = own; *each; each += std::wcslen(each) + 1) {
        const std::wstring_view line = each;
        const std::wstring_view name = line.substr(0, line.find(L'=', 1)); // Windows has names that begin with =
        const auto isIt = [&](const std::wstring& other) { return other.size() == name.size() && _wcsnicmp(other.c_str(), name.data(), name.size()) == 0; };
        if (std::ranges::none_of(without, isIt) && std::ranges::none_of(found, isIt, &GivenVariables::value_type::first)) all.append(line).push_back(L'\0');
    }
    FreeEnvironmentStringsW(own);
    for (const auto& [name, value] : found) all.append(name).append(L"=").append(value).push_back(L'\0');
    for (const std::wstring& each : more) all.append(each).push_back(L'\0');
    return all;
}

void EndWithEditor(void* process) { AssignProcessToJobObject(ChildrenJob(), process); }

std::string JoinFields(const std::vector<std::string>& fields) {
    std::string line;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i) line += '\t';
        for (const char letter : fields[i]) {
            if (letter == '\t') line += "\\t";
            else if (letter == '\n') line += "\\n";
            else if (letter == '\\') line += "\\\\";
            else if (letter != '\r') line += letter;
        }
    }
    return line;
}

std::vector<std::string> SplitFields(std::string_view line) {
    std::vector<std::string> fields(1);
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\t') fields.emplace_back();
        else if (line[i] == '\\' && i + 1 < line.size()) {
            const char next = line[++i];
            fields.back() += next == 't' ? '\t' : next == 'n' ? '\n' : next;
        } else fields.back() += line[i];
    }
    return fields;
}

struct ChildProcess::State {
    HANDLE process = nullptr;
    HANDLE input = nullptr;
    HANDLE output = nullptr;
    /// Holds the program and what it starts, only when they end together.
    HANDLE family = nullptr;
    DWORD id = 0;
    std::string pending;
    /// What the program has no room for, when nobody waits for it.
    std::string unsent;
    bool neverWaits = false;

    void SendWhatFits() {
        DWORD written = 1;
        // Small parts, because Windows takes a part as a whole or not at all.
        for (std::size_t part; written && !unsent.empty(); unsent.erase(0, part)) {
            part = std::min<std::size_t>(unsent.size(), 1 << 16);
            if (!WriteFile(input, unsent.data(), static_cast<DWORD>(part), &written, nullptr)) return unsent.clear(); // it ended
            part = written;
        }
    }

    ~State() {
        if (process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT) family ? TerminateJobObject(family, 1) : TerminateProcess(process, 1);
        Close(family);
        Close(input);
        Close(output);
        Close(process);
    }
};

ChildProcess::ChildProcess() = default;
ChildProcess::~ChildProcess() = default;
ChildProcess::ChildProcess(ChildProcess&&) noexcept = default;
ChildProcess& ChildProcess::operator=(ChildProcess&&) noexcept = default;

bool ChildProcess::Start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables, void (*hold)(void* process)) {
    return Begin(program, arguments, folder, variables, false, hold);
}

bool ChildProcess::StartWithChildren(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables) {
    return Begin(program, arguments, folder, variables, true, EndWithEditor);
}

bool ChildProcess::Begin(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables, bool withChildren, void (*hold)(void* process)) {
    m_state = std::make_unique<State>();
    if (withChildren) m_state->family = CreateJobObjectW(nullptr, nullptr);
    const WaitingProgram started = CreateWaiting(program, arguments, folder, variables);
    m_state->input = started.input, m_state->output = started.output;
    if (!started.process) {
        m_state.reset();
        return false;
    }
    Adopt(started.process, started.thread, started.id, hold);
    return true;
}

WaitingProgram CreateWaiting(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables) {
    WaitingProgram made;
    HANDLE childInput = nullptr, childOutput = nullptr;
    PROCESS_INFORMATION information{};
    if (CreatePipeFor(childInput, made.input, true) && CreatePipeFor(made.output, childOutput, false) && CreateHidden(program, arguments, folder, variables, childInput, childOutput, childOutput, information))
        made.process = information.hProcess, made.thread = information.hThread, made.id = information.dwProcessId;
    else made.problem = GetLastError();
    Close(childInput);
    Close(childOutput);
    return made;
}

WaitingProgram CreateWaitingApart(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables) {
    WaitingProgram made;
    HANDLE childInput = nullptr, childOutput = nullptr, childErrors = nullptr;
    PROCESS_INFORMATION information{};
    if (CreatePipeFor(childInput, made.input, true) && CreatePipeFor(made.output, childOutput, false) && CreatePipeFor(made.errors, childErrors, false) &&
        CreateHidden(program, arguments, folder, variables, childInput, childOutput, childErrors, information, ChildrenJob()))
        made.process = information.hProcess, made.thread = information.hThread, made.id = information.dwProcessId;
    else made.problem = GetLastError();
    Close(childInput);
    Close(childOutput);
    Close(childErrors);
    return made;
}

bool ChildProcess::StartInTerminal(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::wstring& variables, const std::filesystem::path& folder) {
    m_state = std::make_unique<State>();
    std::wstring command = CommandLineOf(program, arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION information{};
    std::wstring all = variables.empty() ? OwnVariables() : variables;
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT, all.data(), folder.empty() ? nullptr : folder.c_str(), &startup, &information)) {
        m_state.reset();
        return false;
    }
    Adopt(information.hProcess, information.hThread, information.dwProcessId, EndWithEditor);
    return true;
}

void ChildProcess::Adopt(void* process, void* thread, unsigned long id, void (*hold)(void* process)) {
    hold(process);
    if (m_state->family) AssignProcessToJobObject(m_state->family, process); // inside of the job of the editor
    ResumeThread(thread);
    CloseHandle(thread);
    m_state->process = process;
    m_state->id = id;
}

void ChildProcess::Send(const std::vector<std::string>& fields) {
    SendLine(JoinFields(fields));
}

void ChildProcess::SendLine(const std::string& text) {
    if (!m_state || !m_state->input) return;
    const std::string line = text + "\n";
    if (m_state->neverWaits) {
        m_state->unsent += line;
        return m_state->SendWhatFits();
    }
    DWORD written = 0;
    WriteFile(m_state->input, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

void ChildProcess::SendAllAndClose(const std::string& text) {
    if (!m_state || !m_state->input) return;
    DWORD written = 0;
    WriteFile(m_state->input, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    Close(m_state->input);
}

void ChildProcess::NeverWait() {
    DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;
    if (m_state && m_state->input) m_state->neverWaits = SetNamedPipeHandleState(m_state->input, &mode, nullptr, nullptr);
}

std::size_t ChildProcess::Waiting() const { return m_state ? m_state->pending.size() + m_state->unsent.size() : 0; }

std::vector<std::string> ChildProcess::ReadLines() {
    std::vector<std::string> lines;
    if (!m_state || !m_state->output) return lines;
    m_state->SendWhatFits();
    std::string& pending = m_state->pending;
    DWORD available = 0, read = 1;
    // As much as there is in one read. Each read takes longer the more pieces wait in the pipe, and a program can fill it with
    // 200 000 short lines: 32 small reads took a second then.
    for (std::size_t total = 0; read && total < kMaxReadPerFrame && PeekNamedPipe(m_state->output, nullptr, 0, nullptr, &available, nullptr) && available; total += read) {
        const std::size_t before = pending.size();
        pending.resize(before + std::min<std::size_t>(available, kMaxReadPerFrame - total));
        if (!ReadFile(m_state->output, pending.data() + before, static_cast<DWORD>(pending.size() - before), &read, nullptr)) read = 0;
        pending.resize(before + read);
    }
    std::size_t start = 0;
    for (std::size_t end; (end = m_state->pending.find('\n', start)) != std::string::npos; start = end + 1) {
        std::string line = m_state->pending.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
    }
    m_state->pending.erase(0, start);
    return lines;
}

bool ChildProcess::IsRunning() const { return m_state && m_state->process && WaitForSingleObject(m_state->process, 0) == WAIT_TIMEOUT; }

unsigned long ChildProcess::ExitCode() const {
    DWORD code = 0;
    if (m_state && !IsRunning()) GetExitCodeProcess(m_state->process, &code);
    return code;
}

unsigned long ChildProcess::Id() const { return m_state ? m_state->id : 0; }

void ChildProcess::Kill() { m_state.reset(); }

ProgramResult RunProgram(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::string& input, const std::wstring& variables, size_t mostOutput) {
    constexpr DWORD kLookEvery = 5; // milliseconds
    ProgramResult result;
    HANDLE childInput = nullptr, toChild = nullptr, output = nullptr, childOutput = nullptr, errors = nullptr, childErrors = nullptr;
    PROCESS_INFORMATION information{};
    result.started = CreatePipeFor(childInput, toChild, true) && CreatePipeFor(output, childOutput, false) && CreatePipeFor(errors, childErrors, false) &&
                     CreateHidden(program, arguments, folder, variables, childInput, childOutput, childErrors, information, ChildrenJob());
    Close(childInput), Close(childOutput), Close(childErrors);
    if (result.started) {
        ResumeThread(information.hThread);
        // Apart, because a long text waits until the program reads it, and the program may wait until somebody reads its own.
        std::thread writer([&] {
            for (size_t from = 0; from < input.size();) {
                DWORD written = 0;
                if (!WriteFile(toChild, input.data() + from, static_cast<DWORD>(std::min<size_t>(input.size() - from, kPipeSize)), &written, nullptr)) break;
                from += written;
            }
            Close(toChild);
        });
        // Until the program ends, and not until its pipes do: what it left running in the background can hold them for hours.
        for (bool isRunning = true; isRunning;) {
            const bool hasOutput = Drain(output, result.output), hasErrors = Drain(errors, result.errors);
            isRunning = WaitForSingleObject(information.hProcess, hasOutput || hasErrors ? 0 : kLookEvery) == WAIT_TIMEOUT;
            if (isRunning && mostOutput && !result.isTooLong && result.output.size() > mostOutput) result.isTooLong = TerminateProcess(information.hProcess, 1) != FALSE;
        }
        Drain(output, result.output), Drain(errors, result.errors);
        writer.join();
        GetExitCodeProcess(information.hProcess, &result.code);
    }
    Close(information.hThread), Close(information.hProcess);
    Close(toChild), Close(output), Close(errors);
    return result;
}

bool OpenProgram(const std::filesystem::path& program, const std::vector<std::string>& arguments) {
    std::wstring command = CommandLineOf(program, arguments);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION information{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &information)) return false;
    CloseHandle(information.hThread);
    CloseHandle(information.hProcess);
    return true;
}

namespace {

/// If Windows ends this process with the editor that opened it.
bool IsInJob() {
    BOOL isInJob = FALSE;
    return IsProcessInJob(GetCurrentProcess(), nullptr, &isInJob) && isInJob;
}

/// Starts a program as if the desktop had opened it. False when it would be in a job even so.
bool CreateFromDesktop(const std::filesystem::path& program, std::wstring command, const std::filesystem::path& folder, PROCESS_INFORMATION& information) {
    DWORD desktop = 0;
    GetWindowThreadProcessId(GetShellWindow(), &desktop);
    HANDLE parent = OpenProcess(PROCESS_CREATE_PROCESS, FALSE, desktop);
    if (!parent) return false;
    // A process is born in the jobs of its parent. To let children leave the job of the editor would let go of those of an
    // agent too, because Git Bash takes every child out of a job that allows it.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &parent, sizeof parent, nullptr, nullptr);
    const BOOL started = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, folder.empty() ? nullptr : folder.c_str(),
                                        &startup.StartupInfo, &information);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    CloseHandle(parent);
    if (!started) return false;
    BOOL isInJob = FALSE;
    const bool isApart = IsProcessInJob(information.hProcess, nullptr, &isInJob) && !isInJob;
    if (isApart) AllowSetForegroundWindow(information.dwProcessId), ResumeThread(information.hThread);
    else TerminateProcess(information.hProcess, EXIT_FAILURE), CloseHandle(information.hProcess);
    CloseHandle(information.hThread);
    return isApart;
}

} // namespace

bool StartApart() {
    PROCESS_INFORMATION information{};
    // When the desktop is in a job too, this one stays, instead of starting again without end.
    if (!IsInJob() || !CreateFromDesktop(OwnProgram(), GetCommandLineW(), {}, information)) return false;
    CloseHandle(information.hProcess);
    return true;
}

void* OpenApart(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder) {
    std::wstring command = CommandLineOf(program, arguments);
    PROCESS_INFORMATION information{};
    if (IsInJob() && CreateFromDesktop(program, command, folder, information)) return information.hProcess;
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.empty() ? nullptr : folder.c_str(), &startup, &information)) return nullptr;
    CloseHandle(information.hThread);
    return information.hProcess;
}

void WorkBehindTheWindow() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }

void ComeFirst(bool isInUse) {
    static Precedence own;
    own.Keep(GetCurrentProcess(), isInUse);
}

unsigned long OwnId() { return GetCurrentProcessId(); }

std::filesystem::path OwnProgram() {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}

std::filesystem::path FindPython() {
    const std::filesystem::path python = FindProgram(L"python.exe");
    // The entry that Windows puts in WindowsApps only opens the store.
    return python.wstring().contains(L"WindowsApps") ? std::filesystem::path() : python;
}

std::filesystem::path FindGit() { return FindProgram(L"git.exe"); }

} // namespace next
