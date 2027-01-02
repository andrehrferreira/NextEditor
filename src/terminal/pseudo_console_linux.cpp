#if !defined(_WIN32)

#include "terminal/pseudo_console.h"
#include "platform/programs.h"
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

std::string WideToUtf8(const std::wstring& text) {
    std::string out;
    out.reserve(text.size());
    for (wchar_t w : text) {
        const auto ch = static_cast<uint32_t>(w);
        if (ch < 0x80) out.push_back(static_cast<char>(ch));
        else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else if (ch < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (ch >> 18)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
}

std::vector<std::string> ParseEnvBlock(const std::wstring& variables) {
    std::vector<std::string> out;
    if (variables.empty()) return out;
    size_t start = 0;
    while (start < variables.size()) {
        const size_t end = variables.find(L'\0', start);
        if (end == start) break;
        const std::wstring entry = variables.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        if (!entry.empty()) out.push_back(WideToUtf8(entry));
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    return out;
}

void CloseFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

struct PseudoConsole::State {
    int masterFd = -1;
    pid_t pid = -1;
    bool exited = false;
    unsigned long exitCode = 0;

    void PollExit() {
        if (pid <= 0 || exited) return;
        int status = 0;
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            exited = true;
            if (WIFEXITED(status)) exitCode = static_cast<unsigned long>(WEXITSTATUS(status));
            else if (WIFSIGNALED(status)) exitCode = 128u + static_cast<unsigned long>(WTERMSIG(status));
        }
    }

    void Close() {
        CloseFd(masterFd);
        if (pid > 0 && !exited) {
            ::kill(pid, SIGHUP);
            int status = 0;
            for (int i = 0; i < 10; ++i) {
                if (::waitpid(pid, &status, WNOHANG) == pid) {
                    exited = true;
                    break;
                }
                ::usleep(10000);
            }
            if (!exited) {
                ::kill(pid, SIGKILL);
                ::waitpid(pid, &status, 0);
                exited = true;
            }
        }
        pid = -1;
    }
};

PseudoConsole::PseudoConsole() : m_state(std::make_unique<State>()) {}

PseudoConsole::~PseudoConsole() {
    if (m_state) m_state->Close();
}

PseudoConsole::PseudoConsole(PseudoConsole&&) noexcept = default;
PseudoConsole& PseudoConsole::operator=(PseudoConsole&&) noexcept = default;

std::string PseudoConsole::Start(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, int columns, int rows, std::wstring variables) {
    if (m_state) m_state->Close();
    struct winsize ws{};
    ws.ws_col = static_cast<unsigned short>(columns > 0 ? columns : 80);
    ws.ws_row = static_cast<unsigned short>(rows > 0 ? rows : 24);

    int masterFd = -1;
    const std::string progStr = program.string();
    const std::string dirStr = folder.string();
    const std::vector<std::string> envStrings = ParseEnvBlock(variables);

    const pid_t pid = ::forkpty(&masterFd, nullptr, nullptr, &ws);
    if (pid < 0) return std::strerror(errno);

    if (pid == 0) {
        if (!dirStr.empty() && ::chdir(dirStr.c_str()) != 0) _exit(126);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);

        if (!envStrings.empty()) {
            std::vector<char*> envp;
            for (const auto& e : envStrings) envp.push_back(const_cast<char*>(e.c_str()));
            envp.push_back(nullptr);
            ::execve(progStr.c_str(), argv.data(), envp.data());
        } else {
            ::execvp(progStr.c_str(), argv.data());
        }
        _exit(127);
    }

    const int flags = ::fcntl(masterFd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(masterFd, F_SETFL, flags | O_NONBLOCK);
    m_state->masterFd = masterFd;
    m_state->pid = pid;
    m_state->exited = false;
    m_state->exitCode = 0;
    return {};
}

bool PseudoConsole::Write(std::string_view text) {
    if (!m_state || m_state->masterFd < 0 || text.size() > kMostTyped) return false;
    size_t sent = 0;
    while (sent < text.size()) {
        const ssize_t n = ::write(m_state->masterFd, text.data() + sent, text.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

std::string PseudoConsole::Read() {
    std::string out;
    if (!m_state || m_state->masterFd < 0) return out;
    char buf[4096];
    for (;;) {
        const ssize_t n = ::read(m_state->masterFd, buf, sizeof(buf));
        if (n > 0) {
            out.append(buf, static_cast<size_t>(n));
        } else {
            break;
        }
    }
    m_state->PollExit();
    return out;
}

std::string PseudoConsole::WaitForMore() {
    if (!m_state || m_state->masterFd < 0) return {};
    struct pollfd pfd{m_state->masterFd, POLLIN, 0};
    const int ready = ::poll(&pfd, 1, 100);
    if (ready > 0) return Read();
    m_state->PollExit();
    return {};
}

void PseudoConsole::Resize(int columns, int rows) {
    if (!m_state || m_state->masterFd < 0) return;
    struct winsize ws{};
    ws.ws_col = static_cast<unsigned short>(columns > 0 ? columns : 80);
    ws.ws_row = static_cast<unsigned short>(rows > 0 ? rows : 24);
    ::ioctl(m_state->masterFd, TIOCSWINSZ, &ws);
}

bool PseudoConsole::IsRunning() const {
    if (!m_state || m_state->pid <= 0) return false;
    m_state->PollExit();
    return !m_state->exited;
}

unsigned long PseudoConsole::ExitCode() const {
    if (!m_state) return 0;
    m_state->PollExit();
    return m_state->exitCode;
}

unsigned long PseudoConsole::Id() const {
    return m_state && m_state->pid > 0 ? static_cast<unsigned long>(m_state->pid) : 0;
}

fs::path PseudoConsole::Folder(bool ofChild) {
    if (!m_state || m_state->pid <= 0) return {};
    FolderOfShell reader;
    return reader.Read(static_cast<unsigned long>(m_state->pid), ofChild);
}

} // namespace next

#endif
