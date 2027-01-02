#if !defined(_WIN32)

#include "platform/process.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace next {
namespace {

namespace fs = std::filesystem;

std::mutex g_varsMutex;
std::function<GivenVariables(const GivenVariables&)> g_findVariables;
GivenVariables g_lastVariables;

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

std::wstring Utf8ToWide(const std::string& text) {
    std::wstring out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        uint32_t cp = c;
        size_t step = 1;
        if ((c & 0xE0) == 0xC0 && i + 1 < text.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3F);
            step = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < text.size()) {
            cp = ((c & 0x0F) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3F) << 6) | (static_cast<unsigned char>(text[i + 2]) & 0x3F);
            step = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < text.size()) {
            cp = ((c & 0x07) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3F) << 12) | ((static_cast<unsigned char>(text[i + 2]) & 0x3F) << 6) | (static_cast<unsigned char>(text[i + 3]) & 0x3F);
            step = 4;
        }
        out.push_back(static_cast<wchar_t>(cp));
        i += step;
    }
    return out;
}

std::vector<std::string> ParseEnvBlock(const std::wstring& variables) {
    std::vector<std::string> out;
    if (variables.empty()) {
        const std::wstring own = OwnVariables();
        size_t start = 0;
        while (start < own.size()) {
            const size_t end = own.find(L'\0', start);
            if (end == start) break;
            const std::wstring entry = own.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
            if (!entry.empty()) out.push_back(WideToUtf8(entry));
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
        return out;
    }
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

void SetNonBlocking(int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

void CloseFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

std::string QuoteArg(const std::string& arg) {
    if (arg.find_first_of(" \t\n\"") == std::string::npos && !arg.empty()) return arg;
    std::string out = "\"";
    for (char c : arg) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

} // namespace

std::string JoinFields(const std::vector<std::string>& fields) {
    std::string line;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) line.push_back('\t');
        for (char c : fields[i]) {
            if (c == '\\') line += "\\\\";
            else if (c == '\t') line += "\\t";
            else if (c == '\n') line += "\\n";
            else if (c == '\r') line += "\\r";
            else line.push_back(c);
        }
    }
    return line;
}

std::vector<std::string> SplitFields(std::string_view line) {
    std::vector<std::string> fields;
    std::string cur;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            const char n = line[++i];
            if (n == 't') cur.push_back('\t');
            else if (n == 'n') cur.push_back('\n');
            else if (n == 'r') cur.push_back('\r');
            else cur.push_back(n);
        } else if (line[i] == '\t') {
            fields.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(line[i]);
        }
    }
    fields.push_back(std::move(cur));
    return fields;
}

void EndWithEditor(void* /*process*/) {}
bool IsChildOfEditor(void* process) {
    const pid_t pid = static_cast<pid_t>(reinterpret_cast<intptr_t>(process));
    if (pid <= 0) return false;
    const std::string statPath = "/proc/" + std::to_string(pid) + "/stat";
    const int fd = ::open(statPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[512] = {};
    const ssize_t n = ::read(fd, buf, sizeof(buf) - 1);
    ::close(fd);
    if (n <= 0) return false;
    const char* closeParen = std::strrchr(buf, ')');
    if (!closeParen) return false;
    long ppid = 0;
    if (std::sscanf(closeParen + 2, "%*c %ld", &ppid) != 1) return false;
    return ppid == static_cast<long>(::getpid());
}

WaitingProgram CreateWaiting(const fs::path& /*program*/, const std::vector<std::string>& /*arguments*/, const fs::path& /*folder*/, const std::wstring& /*variables*/) {
    WaitingProgram waiting;
    waiting.problem = ENOSYS;
    return waiting;
}

WaitingProgram CreateWaitingApart(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables) {
    return CreateWaiting(program, arguments, folder, variables);
}

fs::path HomeOfUser() {
    if (const char* home = std::getenv("HOME"); home && *home) return fs::path(home);
    if (const struct passwd* pw = ::getpwuid(::getuid()); pw && pw->pw_dir) return fs::path(pw->pw_dir);
    return {};
}

struct ChildProcess::State {
    pid_t pid = -1;
    int inFd = -1;
    int outFd = -1;
    bool withChildren = false;
    bool neverWait = false;
    bool exited = false;
    unsigned long exitCode = 0;
    std::string pendingWrite;
    std::string partialLine;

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

    void FlushPending() {
        if (inFd < 0 || pendingWrite.empty()) return;
        const ssize_t n = ::write(inFd, pendingWrite.data(), pendingWrite.size());
        if (n > 0) pendingWrite.erase(0, static_cast<size_t>(n));
    }
};

ChildProcess::ChildProcess() : m_state(std::make_unique<State>()) {}

ChildProcess::~ChildProcess() {
    if (m_state) Kill();
}

ChildProcess::ChildProcess(ChildProcess&&) noexcept = default;
ChildProcess& ChildProcess::operator=(ChildProcess&&) noexcept = default;

bool ChildProcess::Start(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables, void (*hold)(void* process)) {
    return Begin(program, arguments, folder, variables, false, hold);
}

bool ChildProcess::StartWithChildren(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables) {
    return Begin(program, arguments, folder, variables, true, EndWithEditor);
}

bool ChildProcess::StartInTerminal(const fs::path& program, const std::vector<std::string>& arguments, const std::wstring& variables, const fs::path& folder) {
    struct TerminalSpec {
        const wchar_t* name;
        std::vector<std::string> prefix;
    };
    static const TerminalSpec kTerminals[] = {
        {L"ptyxis", {"-s", "--"}},
        {L"gnome-terminal", {"--wait", "--"}},
        {L"x-terminal-emulator", {"-e"}},
        {L"konsole", {"-e"}},
        {L"alacritty", {"-e"}},
        {L"kitty", {"--"}},
        {L"wezterm", {"start", "--"}},
        {L"xterm", {"-e"}},
    };
    for (const TerminalSpec& spec : kTerminals) {
        const fs::path terminal = FindProgram(spec.name);
        if (terminal.empty()) continue;
        std::vector<std::string> wrapped = spec.prefix;
        wrapped.push_back(program.string());
        wrapped.insert(wrapped.end(), arguments.begin(), arguments.end());
        return Begin(terminal, wrapped, folder, variables, true, nullptr);
    }
    return Begin(program, arguments, folder, variables, true, nullptr);
}

bool ChildProcess::Begin(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::wstring& variables, bool withChildren, void (*/*hold*/)(void* process)) {
    Kill();
    int toChild[2]{-1, -1};
    int fromChild[2]{-1, -1};
    if (::pipe(toChild) != 0) return false;
    if (::pipe(fromChild) != 0) {
        CloseFd(toChild[0]);
        CloseFd(toChild[1]);
        return false;
    }

    const std::string progStr = program.string();
    const std::string dirStr = folder.string();
    const std::vector<std::string> envStrings = ParseEnvBlock(variables);

    const pid_t pid = ::fork();
    if (pid < 0) {
        CloseFd(toChild[0]);
        CloseFd(toChild[1]);
        CloseFd(fromChild[0]);
        CloseFd(fromChild[1]);
        return false;
    }

    if (pid == 0) {
        if (withChildren) ::setpgid(0, 0);
        ::dup2(toChild[0], STDIN_FILENO);
        ::dup2(fromChild[1], STDOUT_FILENO);
        ::dup2(fromChild[1], STDERR_FILENO);
        ::close(toChild[0]);
        ::close(toChild[1]);
        ::close(fromChild[0]);
        ::close(fromChild[1]);
        if (!dirStr.empty() && ::chdir(dirStr.c_str()) != 0) _exit(126);

        std::vector<char*> argv;
        argv.reserve(arguments.size() + 2);
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);

        std::vector<char*> envp;
        envp.reserve(envStrings.size() + 1);
        for (const auto& e : envStrings) envp.push_back(const_cast<char*>(e.c_str()));
        envp.push_back(nullptr);

        ::execve(progStr.c_str(), argv.data(), envp.data());
        _exit(127);
    }

    CloseFd(toChild[0]);
    CloseFd(fromChild[1]);
    SetNonBlocking(fromChild[0]);
    m_state->pid = pid;
    m_state->inFd = toChild[1];
    m_state->outFd = fromChild[0];
    m_state->withChildren = withChildren;
    m_state->exited = false;
    m_state->exitCode = 0;
    m_state->pendingWrite.clear();
    m_state->partialLine.clear();
    return true;
}

void ChildProcess::Adopt(void* /*process*/, void* /*thread*/, unsigned long /*id*/, void (*/*hold*/)(void* process)) {}

void ChildProcess::Send(const std::vector<std::string>& fields) {
    SendLine(JoinFields(fields));
}

void ChildProcess::SendLine(const std::string& text) {
    if (!m_state || m_state->inFd < 0) return;
    std::string data = text;
    if (data.empty() || data.back() != '\n') data.push_back('\n');
    if (m_state->neverWait) {
        m_state->pendingWrite += data;
        m_state->FlushPending();
        return;
    }
    size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t n = ::write(m_state->inFd, data.data() + sent, data.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        sent += static_cast<size_t>(n);
    }
}

void ChildProcess::SendAllAndClose(const std::string& text) {
    if (!m_state || m_state->inFd < 0) return;
    size_t sent = 0;
    while (sent < text.size()) {
        const ssize_t n = ::write(m_state->inFd, text.data() + sent, text.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        sent += static_cast<size_t>(n);
    }
    CloseFd(m_state->inFd);
}

void ChildProcess::NeverWait() {
    if (!m_state) return;
    m_state->neverWait = true;
    if (m_state->inFd >= 0) SetNonBlocking(m_state->inFd);
}

std::size_t ChildProcess::Waiting() const {
    if (!m_state) return 0;
    return m_state->partialLine.size() + m_state->pendingWrite.size();
}

std::vector<std::string> ChildProcess::ReadLines() {
    std::vector<std::string> lines;
    if (!m_state) return lines;
    m_state->FlushPending();
    if (m_state->outFd >= 0) {
        char buf[4096];
        for (;;) {
            const ssize_t n = ::read(m_state->outFd, buf, sizeof(buf));
            if (n > 0) {
                m_state->partialLine.append(buf, static_cast<size_t>(n));
            } else if (n == 0) {
                CloseFd(m_state->outFd);
                break;
            } else {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                if (errno == EINTR) continue;
                CloseFd(m_state->outFd);
                break;
            }
        }
    }
    size_t pos = 0;
    while ((pos = m_state->partialLine.find('\n')) != std::string::npos) {
        std::string line = m_state->partialLine.substr(0, pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        m_state->partialLine.erase(0, pos + 1);
    }
    m_state->PollExit();
    return lines;
}

std::vector<std::string> ChildProcess::ReadLastLines() {
    auto lines = ReadLines();
    if (m_state && !m_state->partialLine.empty()) {
        std::string last = std::move(m_state->partialLine);
        if (!last.empty() && last.back() == '\r') last.pop_back();
        lines.push_back(std::move(last));
        m_state->partialLine.clear();
    }
    return lines;
}

bool ChildProcess::IsRunning() const {
    if (!m_state || m_state->pid <= 0) return false;
    m_state->PollExit();
    return !m_state->exited;
}

unsigned long ChildProcess::ExitCode() const {
    if (!m_state) return 0;
    m_state->PollExit();
    return m_state->exitCode;
}

unsigned long ChildProcess::Id() const {
    return m_state && m_state->pid > 0 ? static_cast<unsigned long>(m_state->pid) : 0;
}

void ChildProcess::Kill() {
    if (!m_state) return;
    CloseFd(m_state->inFd);
    CloseFd(m_state->outFd);
    if (m_state->pid > 0 && !m_state->exited) {
        const pid_t target = m_state->withChildren ? -m_state->pid : m_state->pid;
        ::kill(target, SIGTERM);
        int status = 0;
        for (int i = 0; i < 10; ++i) {
            if (::waitpid(m_state->pid, &status, WNOHANG) == m_state->pid) {
                m_state->exited = true;
                break;
            }
            ::usleep(10000);
        }
        if (!m_state->exited) {
            ::kill(target, SIGKILL);
            ::waitpid(m_state->pid, &status, 0);
            m_state->exited = true;
        }
        if (WIFEXITED(status)) m_state->exitCode = static_cast<unsigned long>(WEXITSTATUS(status));
        else if (WIFSIGNALED(status)) m_state->exitCode = 128u + static_cast<unsigned long>(WTERMSIG(status));
    }
    m_state->pid = -1;
}

void GiveVariables(std::function<GivenVariables(const GivenVariables& before)> find) {
    std::lock_guard lock(g_varsMutex);
    g_findVariables = std::move(find);
}

std::wstring OwnVariables() {
    std::vector<std::pair<std::wstring, std::wstring>> vars;
    if (environ) {
        for (char** p = environ; *p; ++p) {
            std::string entry(*p);
            const size_t eq = entry.find('=');
            if (eq == std::string::npos) continue;
            vars.emplace_back(Utf8ToWide(entry.substr(0, eq)), Utf8ToWide(entry.substr(eq + 1)));
        }
    }
    std::function<GivenVariables(const GivenVariables&)> finder;
    GivenVariables previous;
    {
        std::lock_guard lock(g_varsMutex);
        finder = g_findVariables;
        previous = g_lastVariables;
    }
    if (finder) {
        GivenVariables given = finder(previous);
        {
            std::lock_guard lock(g_varsMutex);
            g_lastVariables = given;
        }
        for (const auto& [name, val] : given) {
            auto it = std::ranges::find_if(vars, [&](const auto& pair) { return pair.first == name; });
            if (it != vars.end()) it->second = val;
            else vars.emplace_back(name, val);
        }
    }
    std::wstring block;
    for (const auto& [name, val] : vars) {
        block += name;
        block.push_back(L'=');
        block += val;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

std::wstring VariablesWith(const std::vector<std::wstring>& without, const std::vector<std::wstring>& more) {
    const std::wstring own = OwnVariables();
    std::wstring out;
    size_t start = 0;
    while (start < own.size()) {
        const size_t end = own.find(L'\0', start);
        if (end == start) break;
        const std::wstring entry = own.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
        const size_t eq = entry.find(L'=');
        const std::wstring name = eq == std::wstring::npos ? entry : entry.substr(0, eq);
        const bool skip = std::ranges::find(without, name) != without.end();
        if (!skip && !entry.empty()) {
            out += entry;
            out.push_back(L'\0');
        }
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    for (const auto& entry : more) {
        out += entry;
        out.push_back(L'\0');
    }
    out.push_back(L'\0');
    return out;
}

ProgramResult RunProgram(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder, const std::string& input, const std::wstring& variables, size_t mostOutput) {
    ProgramResult result;
    int inPipe[2]{-1, -1};
    int outPipe[2]{-1, -1};
    int errPipe[2]{-1, -1};
    if (::pipe(inPipe) != 0 || ::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        CloseFd(inPipe[0]); CloseFd(inPipe[1]);
        CloseFd(outPipe[0]); CloseFd(outPipe[1]);
        CloseFd(errPipe[0]); CloseFd(errPipe[1]);
        return result;
    }

    const std::string progStr = program.string();
    const std::string dirStr = folder.string();
    const std::vector<std::string> envStrings = ParseEnvBlock(variables);

    const pid_t pid = ::fork();
    if (pid < 0) {
        CloseFd(inPipe[0]); CloseFd(inPipe[1]);
        CloseFd(outPipe[0]); CloseFd(outPipe[1]);
        CloseFd(errPipe[0]); CloseFd(errPipe[1]);
        return result;
    }
    if (pid == 0) {
        ::dup2(inPipe[0], STDIN_FILENO);
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        if (!dirStr.empty() && ::chdir(dirStr.c_str()) != 0) _exit(126);

        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);

        std::vector<char*> envp;
        for (const auto& e : envStrings) envp.push_back(const_cast<char*>(e.c_str()));
        envp.push_back(nullptr);

        ::execve(progStr.c_str(), argv.data(), envp.data());
        _exit(127);
    }

    result.started = true;
    CloseFd(inPipe[0]);
    CloseFd(outPipe[1]);
    CloseFd(errPipe[1]);

    if (!input.empty()) {
        size_t sent = 0;
        while (sent < input.size()) {
            const ssize_t n = ::write(inPipe[1], input.data() + sent, input.size() - sent);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            sent += static_cast<size_t>(n);
        }
    }
    CloseFd(inPipe[1]);

    SetNonBlocking(outPipe[0]);
    SetNonBlocking(errPipe[0]);
    char buf[4096];
    while (outPipe[0] >= 0 || errPipe[0] >= 0) {
        struct pollfd fds[2]{};
        nfds_t nfds = 0;
        if (outPipe[0] >= 0) fds[nfds++] = {outPipe[0], POLLIN, 0};
        if (errPipe[0] >= 0) fds[nfds++] = {errPipe[0], POLLIN, 0};
        const int ready = ::poll(fds, nfds, 100);
        if (ready < 0 && errno == EINTR) continue;

        auto drain = [&](int& fd, std::string& target) {
            if (fd < 0) return;
            for (;;) {
                const ssize_t n = ::read(fd, buf, sizeof(buf));
                if (n > 0) {
                    target.append(buf, static_cast<size_t>(n));
                    if (mostOutput > 0 && result.output.size() + result.errors.size() > mostOutput) {
                        result.isTooLong = true;
                        ::kill(pid, SIGKILL);
                        CloseFd(outPipe[0]);
                        CloseFd(errPipe[0]);
                        return;
                    }
                } else if (n == 0) {
                    CloseFd(fd);
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    CloseFd(fd);
                    break;
                }
            }
        };
        drain(outPipe[0], result.output);
        drain(errPipe[0], result.errors);
    }

    int status = 0;
    ::waitpid(pid, &status, 0);
    if (WIFEXITED(status)) result.code = static_cast<unsigned long>(WEXITSTATUS(status));
    else if (WIFSIGNALED(status)) result.code = 128u + static_cast<unsigned long>(WTERMSIG(status));
    return result;
}

fs::path FindProgram(const wchar_t* name) {
    if (!name || !*name) return {};
    const std::string target = WideToUtf8(name);
    if (target.find('/') != std::string::npos) {
        return ::access(target.c_str(), X_OK) == 0 ? fs::path(target) : fs::path{};
    }
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv) return {};
    const std::string paths(pathEnv);
    size_t start = 0;
    while (start <= paths.size()) {
        const size_t sep = paths.find(':', start);
        const std::string dir = paths.substr(start, sep == std::string::npos ? std::string::npos : sep - start);
        if (!dir.empty() && dir != ".") {
            const fs::path candidate = fs::path(dir) / target;
            if (::access(candidate.c_str(), X_OK) == 0 && !fs::is_directory(candidate)) return candidate;
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    return {};
}

std::wstring CommandLineOf(const fs::path& program, const std::vector<std::string>& arguments) {
    std::string cmd = QuoteArg(program.string());
    for (const auto& a : arguments) {
        cmd.push_back(' ');
        cmd += QuoteArg(a);
    }
    return Utf8ToWide(cmd);
}

bool OpenProgram(const fs::path& program, const std::vector<std::string>& arguments) {
    const std::string progStr = program.string();
    const pid_t pid = ::fork();
    if (pid < 0) return false;
    if (pid == 0) {
        ::setsid();
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(progStr.c_str(), argv.data());
        _exit(127);
    }
    return true;
}

bool StartApart() { return false; }

void* OpenApart(const fs::path& program, const std::vector<std::string>& arguments, const fs::path& folder) {
    const std::string progStr = program.string();
    const std::string dirStr = folder.string();
    const pid_t pid = ::fork();
    if (pid < 0) return nullptr;
    if (pid == 0) {
        ::setsid();
        if (!dirStr.empty() && ::chdir(dirStr.c_str()) != 0) _exit(126);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(progStr.c_str(), argv.data());
        _exit(127);
    }
    return reinterpret_cast<void*>(static_cast<intptr_t>(pid));
}

fs::path OwnProgram() {
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
}

unsigned long OwnId() {
    return static_cast<unsigned long>(::getpid());
}

void ComeFirst(bool /*isInUse*/) {}

fs::path FindPython() {
    if (const fs::path p = FindProgram(L"python3"); !p.empty()) return p;
    return FindProgram(L"python");
}

fs::path FindGit() {
    return FindProgram(L"git");
}

} // namespace next

#endif
