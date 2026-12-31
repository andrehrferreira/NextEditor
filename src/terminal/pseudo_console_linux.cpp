#include "terminal/pseudo_console.h"
#include "platform/process.h"
#include "platform/programs.h"
#include "platform/spawn_linux.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

constexpr size_t kMostInFrame = 1 << 18;
constexpr size_t kMostAtOnce = 1 << 16;
/// What the programs of a terminal have to end after they are told that it closed.
constexpr auto kToEnd = std::chrono::seconds(1);

winsize SizeOf(int columns, int rows) {
    return {static_cast<unsigned short>(std::clamp(rows, 1, 1000)), static_cast<unsigned short>(std::clamp(columns, 1, 1000)), 0, 0};
}

/// These, with what says to a program what this terminal can do.
std::vector<std::string> VariablesOfTerminal(std::vector<std::string> variables) {
    std::erase_if(variables, [](const std::string& each) { return each.starts_with("TERM=") || each.starts_with("COLORTERM="); });
    variables.insert(variables.end(), {"TERM=xterm-256color", "COLORTERM=truecolor"});
    return variables;
}

/// SIGKILL for what SIGHUP did not end. The process is not waited for until then, so its number stays its own.
void EndAfterAWhile(pid_t process, pid_t front) {
    std::thread([process, front] {
        const auto until = std::chrono::steady_clock::now() + kToEnd;
        siginfo_t ended{};
        while (std::chrono::steady_clock::now() < until && waitid(P_PID, static_cast<id_t>(process), &ended, WEXITED | WNOHANG | WNOWAIT) == 0 && !ended.si_pid)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (front > 1 && front != process) kill(-front, SIGKILL);
        kill(-process, SIGKILL);
        while (waitpid(process, nullptr, 0) < 0 && errno == EINTR) {
        }
    }).detach();
}

/// The program ended, whether somebody took its code already or not. From any thread.
bool HasEnded(pid_t process) {
    siginfo_t ended{};
    return waitid(P_PID, static_cast<id_t>(process), &ended, WEXITED | WNOHANG | WNOWAIT) != 0 || ended.si_pid != 0;
}

} // namespace

struct PseudoConsole::State {
    /// The end of the terminal that the editor has.
    int terminal = -1;
    pid_t process = -1;
    bool isEnded = false;
    unsigned long code = 0;
    FolderOfShell folder;
    /// A program that is busy may not read, and the editor cannot wait for it.
    std::unique_ptr<PipeFeeder> input;

    bool IsRunning() {
        if (process > 0 && !isEnded) isEnded = Reap(process, code);
        return process > 0 && !isEnded;
    }

    ~State() {
        const bool isRunning = IsRunning();
        const pid_t front = isRunning ? tcgetpgrp(terminal) : -1; // what runs in front of the shell, in a group of its own
        if (isRunning) {
            if (front > 1 && front != process) kill(-front, SIGHUP);
            kill(-process, SIGHUP);
        }
        input.reset();
        CloseDescriptor(terminal);
        if (isRunning) EndAfterAWhile(process, front);
    }
};

PseudoConsole::PseudoConsole() = default;
PseudoConsole::~PseudoConsole() = default;
PseudoConsole::PseudoConsole(PseudoConsole&&) noexcept = default;
PseudoConsole& PseudoConsole::operator=(PseudoConsole&&) noexcept = default;

std::string PseudoConsole::Start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, int columns, int rows, std::wstring variables) { // as the header, for Windows. NOLINT(performance-unnecessary-value-param)
    auto state = std::make_unique<State>();
    const winsize size = SizeOf(columns, rows);
    int child = -1;
    if (openpty(&state->terminal, &child, nullptr, nullptr, &size) < 0) return std::strerror(errno);
    fcntl(state->terminal, F_SETFD, FD_CLOEXEC), fcntl(child, F_SETFD, FD_CLOEXEC);
    // SIGHUP when the editor ends, which a shell passes on to what it left in the background.
    state->process = StartChild({.program = program, .arguments = arguments, .folder = folder, .variables = VariablesOfTerminal(LinesOfVariables(variables.empty() ? OwnVariables() : variables)), .input = child, .output = child, .errors = child, .endSignal = SIGHUP, .isTerminal = true, .hold = {}});
    const int problem = errno;
    CloseDescriptor(child);
    if (state->process < 0) return std::strerror(problem);
    state->input = std::make_unique<PipeFeeder>(fcntl(state->terminal, F_DUPFD_CLOEXEC, 0));
    DoNotWait(state->terminal);
    m_state = std::move(state);
    return "";
}

bool PseudoConsole::Write(std::string_view text) {
    if (!m_state || text.empty()) return true;
    if (m_state->input->Waiting() + text.size() > kMostTyped) return false;
    m_state->input->Write(text);
    return true;
}

std::string PseudoConsole::Read() {
    std::string text;
    char block[8192];
    while (m_state && text.size() < kMostInFrame) {
        const ssize_t read = ::read(m_state->terminal, block, sizeof block);
        if (read > 0) text.append(block, static_cast<size_t>(read));
        else if (read == 0 || errno != EINTR) break; // nothing now, or nobody has the other end
    }
    return text;
}

std::string PseudoConsole::WaitForMore() {
    constexpr int kLookEvery = 100; // milliseconds: what the program started can hold the terminal open after it ended
    if (!m_state) return {};
    std::string text(kMostAtOnce, '\0');
    while (true) {
        const bool hasEnded = HasEnded(m_state->process);
        pollfd more{m_state->terminal, POLLIN, 0};
        const int ready = poll(&more, 1, hasEnded ? 0 : kLookEvery);
        if (ready < 0 && errno != EINTR) return {};
        if (ready <= 0) {
            if (ready == 0 && hasEnded) return {}; // it wrote its last words before it ended, and they were read
            continue;
        }
        const ssize_t read = ::read(m_state->terminal, text.data(), text.size());
        if (read > 0) return text.resize(static_cast<size_t>(read)), text;
        if (read == 0 || (errno != EINTR && errno != EAGAIN)) return {}; // nobody has the other end
    }
}

void PseudoConsole::Resize(int columns, int rows) {
    if (!m_state) return;
    const winsize size = SizeOf(columns, rows);
    ioctl(m_state->terminal, TIOCSWINSZ, &size);
}

bool PseudoConsole::DrawsAgain() { return false; }

bool PseudoConsole::IsRunning() const { return m_state && m_state->IsRunning(); }

unsigned long PseudoConsole::ExitCode() const { return m_state && !m_state->IsRunning() ? m_state->code : 0; }

std::filesystem::path PseudoConsole::Folder(bool ofChild) { return IsRunning() ? m_state->folder.Read(Id(), ofChild) : std::filesystem::path(); }

unsigned long PseudoConsole::Id() const { return m_state ? static_cast<unsigned long>(m_state->process) : 0; }

} // namespace next
