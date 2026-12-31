#include "platform/process.h"
#include "platform/places.h"
#include "platform/procfs_linux.h"
#include "platform/spawn_linux.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

/// As much as Linux gives to a pipe of a person without asking the system.
constexpr int kPipeSize = 1 << 20;
constexpr std::size_t kMaxReadPerFrame = 1 << 18;
constexpr int kBehind = 5;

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

/// UTF-8 as the wide text of the headers. A byte that is not UTF-8 is kept as one of U+DC80 to U+DCFF, which Utf8 puts back.
std::wstring Wide(std::string_view text) {
    std::wstring result;
    for (size_t at = 0; at < text.size();) {
        const auto first = static_cast<unsigned char>(text[at]);
        const size_t length = first < 0x80 ? 1 : first >> 5 == 6 ? 2 : first >> 4 == 14 ? 3 : first >> 3 == 30 ? 4 : 0;
        uint32_t code = length == 1 ? first : first & (0x3F >> (length ? length - 1 : 0));
        bool isRight = length && at + length <= text.size();
        for (size_t i = 1; isRight && i < length; ++i) {
            const auto next = static_cast<unsigned char>(text[at + i]);
            isRight = next >> 6 == 2;
            code = code << 6 | (next & 63);
        }
        result += static_cast<wchar_t>(isRight ? code : 0xDC00u + first);
        at += isRight ? length : 1;
    }
    return result;
}

std::string_view NameOf(std::string_view variable) { return variable.substr(0, variable.find('=')); }

void* HandleOf(pid_t process) { return reinterpret_cast<void*>(static_cast<intptr_t>(process)); }

/// Takes what is in a pipe now, at most this much. Closes it when the other side did.
void Drain(int& pipe, std::string& text, size_t most) {
    char block[8192];
    for (size_t taken = 0; pipe >= 0 && taken < most;) {
        const ssize_t read = ::read(pipe, block, std::min(sizeof block, most - taken));
        if (read > 0) text.append(block, static_cast<size_t>(read)), taken += static_cast<size_t>(read);
        else if (read < 0 && errno == EINTR) continue;
        else {
            if (read == 0) CloseDescriptor(pipe);
            break;
        }
    }
}

/// The last of a program that ended: what is there, and not what something that it left behind goes on writing.
void DrainRest(int& pipe, std::string& text) {
    int there = 0;
    if (pipe >= 0 && ioctl(pipe, FIONREAD, &there) == 0 && there > 0) Drain(pipe, text, static_cast<size_t>(there));
}

bool IsNameOfEditor(const std::string& name) { return name == "nexteditor" || name.starts_with("nexteditor_"); }

/// If this program was started from inside of an editor, by an agent or in a terminal of it.
bool IsInsideEditor() {
    ProcessStat stat;
    for (pid_t process = getppid(); process > 1; process = stat.parent) {
        if (IsNameOfEditor(ExeOf(process).filename().string())) return true;
        if (!ReadStat(fs::path("/proc") / std::to_string(process), stat)) break;
    }
    return false;
}

std::vector<std::string> LinesFor(const std::wstring& variables) { return LinesOfVariables(variables.empty() ? OwnVariables() : variables); }

pid_t StartAlone(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder) {
    return StartChild({.program = program, .arguments = arguments, .folder = folder, .variables = {}, .isApart = true, .hold = {}});
}

} // namespace

std::vector<std::string> LinesOfVariables(const std::wstring& variables) {
    std::vector<std::string> lines;
    for (size_t from = 0; from < variables.size();) {
        const size_t end = std::min(variables.find(L'\0', from), variables.size());
        std::string line;
        for (const wchar_t letter : std::wstring_view(variables).substr(from, end - from)) {
            const std::u32string one(1, static_cast<char32_t>(letter));
            if (letter >= 0xDC80 && letter <= 0xDCFF) line += static_cast<char>(letter - 0xDC00);
            else line += fs::path(one).string();
        }
        lines.push_back(std::move(line));
        from = end + 1;
    }
    return lines;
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
    // Linux takes the first of two with one name, so a new value takes the old one out.
    const auto isIn = [&more](const std::wstring_view name) { return std::ranges::any_of(more, [&](const std::wstring& other) { return std::wstring_view(other).substr(0, other.find(L'=')) == name; }); };
    std::wstring all;
    for (char** each = environ; *each; ++each) {
        const std::wstring line = Wide(*each);
        const std::wstring_view name = std::wstring_view(line).substr(0, line.find(L'='));
        if (!isIn(name) && std::ranges::find(without, name) == without.end() && std::ranges::find(found, name, &GivenVariables::value_type::first) == found.end()) all.append(line).push_back(L'\0');
    }
    for (const auto& [name, value] : found)
        if (!isIn(name)) all.append(name).append(L"=").append(value).push_back(L'\0');
    for (const std::wstring& each : more) all.append(each).push_back(L'\0');
    return all;
}

/// Every child asks Linux itself to end it with the editor, before its program runs (spawn_linux.cpp).
void EndWithEditor(void*) {}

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
    pid_t process = -1;
    std::unique_ptr<PipeFeeder> input;
    int output = -1;
    bool isEnded = false;
    unsigned long code = 0;
    std::string pending;

    bool IsRunning() {
        if (process > 0 && !isEnded) isEnded = Reap(process, code);
        return process > 0 && !isEnded;
    }

    ~State() {
        // What it started goes too: no job of Windows takes that later, when the editor ends.
        if (IsRunning()) KillAndReap(process, true);
        CloseDescriptor(output);
    }
};

ChildProcess::ChildProcess() = default;
ChildProcess::~ChildProcess() = default;
ChildProcess::ChildProcess(ChildProcess&&) noexcept = default;
ChildProcess& ChildProcess::operator=(ChildProcess&&) noexcept = default;

bool ChildProcess::Start(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables, void (*hold)(void* process)) {
    return Begin(program, arguments, folder, variables, false, hold);
}

bool ChildProcess::StartWithChildren(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables) {
    return Begin(program, arguments, folder, variables, true, EndWithEditor);
}

bool ChildProcess::Begin(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables, bool, void (*hold)(void* process)) {
    m_state = std::make_unique<State>();
    int childInput = -1, input = -1, childOutput = -1;
    pid_t process = -1;
    if (OpenPipe(childInput, input) && OpenPipe(m_state->output, childOutput)) {
        fcntl(input, F_SETPIPE_SZ, kPipeSize);
        process = StartChild({.program = program, .arguments = arguments, .folder = folder, .variables = LinesFor(variables), .input = childInput, .output = childOutput, .errors = childOutput,
                              .endSignal = SIGTERM, // when the editor breaks, the program can still end what it started
                              .hold = [hold](pid_t child) { hold(HandleOf(child)); }});
    }
    CloseDescriptor(childInput), CloseDescriptor(childOutput);
    if (process < 0) {
        CloseDescriptor(input);
        m_state.reset();
        return false;
    }
    m_state->process = process;
    m_state->input = std::make_unique<PipeFeeder>(input);
    DoNotWait(m_state->output);
    return true;
}

bool ChildProcess::StartInTerminal(const fs::path& program, const std::vector<std::string>& arguments, const std::wstring& variables, const fs::path& folder) {
    fs::path terminal;
    std::vector<std::string> words;
    for (const char* name : {"x-terminal-emulator", "gnome-terminal", "konsole", "xterm"}) {
        terminal = FindInPath(name);
        if (terminal.empty()) continue;
        std::error_code problem;
        const std::string kind = fs::canonical(terminal, problem).filename().string();
        // Without these, the program that starts ends at once, and the editor could not tell when the person is done.
        if (kind.starts_with("gnome-terminal")) {
            if (const fs::path own = FindInPath("gnome-terminal"); !own.empty()) terminal = own, words = {"--wait", "--"};
            else words = {"-e"};
        } else if (kind.starts_with("konsole")) words = {"--nofork", "-e"};
        else words = {"-e"};
        break;
    }
    if (terminal.empty()) {
        m_state.reset();
        return false;
    }
    // A terminal of the desktop can have variables of its own, so the ones that differ are said to it too. Not all of them, because
    // everybody on the computer can read the arguments of a program.
    const std::vector<std::string> wanted = LinesFor(variables), own = AllVariables();
    words.emplace_back("/usr/bin/env");
    for (const std::string& each : own)
        if (std::ranges::none_of(wanted, [&](const std::string& other) { return NameOf(other) == NameOf(each); })) words.insert(words.end(), {"-u", std::string(NameOf(each))});
    for (const std::string& each : wanted)
        if (std::ranges::find(own, each) == own.end()) words.push_back(each);
    words.push_back(program.string());
    words.insert(words.end(), arguments.begin(), arguments.end());
    m_state = std::make_unique<State>();
    m_state->process = StartChild({.program = terminal, .arguments = words, .folder = folder, .variables = wanted, .hold = {}});
    if (m_state->process > 0) return true;
    m_state.reset();
    return false;
}

void ChildProcess::Send(const std::vector<std::string>& fields) {
    SendLine(JoinFields(fields));
}

void ChildProcess::SendLine(const std::string& text) {
    if (m_state && m_state->input) m_state->input->Write(text + "\n");
}

void ChildProcess::SendAllAndClose(const std::string& text) {
    if (!m_state || !m_state->input) return;
    m_state->input->Write(text);
    m_state->input->CloseWhenSent();
}

/// Send never waits here: a thread of its own gives the program what it has no room for.
void ChildProcess::NeverWait() {}

std::size_t ChildProcess::Waiting() const { return m_state ? m_state->pending.size() + (m_state->input ? m_state->input->Waiting() : 0) : 0; }

std::vector<std::string> ChildProcess::ReadLines() {
    std::vector<std::string> lines;
    if (!m_state) return lines;
    Drain(m_state->output, m_state->pending, kMaxReadPerFrame);
    std::size_t start = 0;
    for (std::size_t end; (end = m_state->pending.find('\n', start)) != std::string::npos; start = end + 1) {
        std::string line = m_state->pending.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
    }
    m_state->pending.erase(0, start);
    return lines;
}

bool ChildProcess::IsRunning() const { return m_state && m_state->IsRunning(); }

unsigned long ChildProcess::ExitCode() const { return m_state && !m_state->IsRunning() ? m_state->code : 0; }

unsigned long ChildProcess::Id() const { return m_state ? static_cast<unsigned long>(m_state->process) : 0; }

void ChildProcess::Kill() { m_state.reset(); }

ProgramResult RunProgram(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::string& input, const std::wstring& variables, size_t mostOutput) {
    constexpr int kLookEvery = 5; // milliseconds
    constexpr size_t kAtOnce = 1 << 20;
    ProgramResult result;
    int childInput = -1, toChild = -1, output = -1, childOutput = -1, errors = -1, childErrors = -1;
    pid_t process = -1;
    if (OpenPipe(childInput, toChild) && OpenPipe(output, childOutput) && OpenPipe(errors, childErrors))
        process = StartChild({.program = program, .arguments = arguments, .folder = folder, .variables = LinesFor(variables), .input = childInput, .output = childOutput, .errors = childErrors, .hold = {}});
    CloseDescriptor(childInput), CloseDescriptor(childOutput), CloseDescriptor(childErrors);
    result.started = process > 0;
    if (result.started) {
        DoNotWait(toChild), DoNotWait(output), DoNotWait(errors);
        size_t sent = 0;
        if (input.empty()) CloseDescriptor(toChild);
        // Until the program ends, and not until its pipes do: what it left running in the background can hold them for hours.
        for (bool isRunning = true; isRunning;) {
            pollfd pipes[] = {{output, POLLIN, 0}, {errors, POLLIN, 0}, {toChild, POLLOUT, 0}};
            poll(pipes, 3, kLookEvery); // a closed one is -1, which it skips
            if (toChild >= 0) {
                const ssize_t written = write(toChild, input.data() + sent, input.size() - sent);
                if (written > 0) sent += static_cast<size_t>(written);
                if (sent == input.size() || (written < 0 && errno != EAGAIN && errno != EINTR)) CloseDescriptor(toChild);
            }
            Drain(output, result.output, kAtOnce), Drain(errors, result.errors, kAtOnce);
            isRunning = !Reap(process, result.code);
            if (isRunning && mostOutput && !result.isTooLong && result.output.size() > mostOutput) result.isTooLong = kill(process, SIGKILL) == 0;
        }
        DrainRest(output, result.output), DrainRest(errors, result.errors);
    }
    CloseDescriptor(toChild), CloseDescriptor(output), CloseDescriptor(errors);
    return result;
}

bool OpenProgram(const fs::path& program, const std::vector<std::string>& arguments) { return StartAlone(program, arguments, {}) > 0; }

bool StartApart() {
    if (!IsInsideEditor()) return false;
    std::vector<std::string> arguments = ArgumentsOfProcess(getpid());
    if (arguments.empty()) return false;
    arguments.erase(arguments.begin());
    return StartAlone(OwnProgram(), arguments, {}) > 0;
}

void* OpenApart(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder) {
    const pid_t process = StartAlone(program, arguments, folder);
    return process > 0 ? HandleOf(process) : nullptr;
}

/// Linux gives a higher priority only to the administrator, so there is nothing to ask for.
void ComeFirst(bool) {}

/// On Linux each thread has a priority of its own.
void WorkBehindTheWindow() { setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), kBehind); }

unsigned long OwnId() { return static_cast<unsigned long>(getpid()); }

fs::path OwnProgram() {
    // An update puts another file in this place while the editor runs, and Linux would say then that this one is deleted.
    static const fs::path own = ExeOf(getpid());
    return own;
}

fs::path FindPython() { return FindInPath("python3"); }

fs::path FindGit() { return FindInPath("git"); }

} // namespace next
