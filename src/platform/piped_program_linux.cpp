#if !defined(_WIN32)

#include "platform/piped_program.h"
#include "platform/process.h"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <deque>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

void CloseFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

void SetNonBlocking(int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

} // namespace

struct PipedProgram::State {
    std::mutex mutex;
    std::atomic<bool> ending = false;
    std::atomic<bool> closeInput = false;
    std::atomic<unsigned long> pid = 0;
    std::atomic<size_t> unsent = 0;
    int inFd = -1;
    std::deque<std::pair<size_t, std::function<std::string()>>> outgoing;
    std::thread runner;
};

void PipedProgram::Start(Calls calls) {
    End();
    auto state = std::make_shared<State>();
    m_state = state;
    state->runner = std::thread([state, calls = std::move(calls)] { Run(state, calls); });
}

void PipedProgram::Run(const std::shared_ptr<State>& state, const Calls& calls) {
    Launch launch = calls.find ? calls.find() : Launch{};
    if (state->ending) {
        if (calls.ended) calls.ended("Canceled");
        return;
    }
    if (!launch.problem.empty() || launch.program.empty()) {
        if (calls.ended) calls.ended(launch.problem.empty() ? "Program not found" : launch.problem);
        return;
    }

    int inPipe[2]{-1, -1}, outPipe[2]{-1, -1}, errPipe[2]{-1, -1};
    if (::pipe(inPipe) != 0 || ::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        CloseFd(inPipe[0]); CloseFd(inPipe[1]);
        CloseFd(outPipe[0]); CloseFd(outPipe[1]);
        CloseFd(errPipe[0]); CloseFd(errPipe[1]);
        if (calls.ended) calls.ended("Failed to create pipes");
        return;
    }

    const std::string progStr = launch.program.string();
    const std::string dirStr = launch.folder.string();
    const pid_t child = ::fork();
    if (child < 0) {
        CloseFd(inPipe[0]); CloseFd(inPipe[1]);
        CloseFd(outPipe[0]); CloseFd(outPipe[1]);
        CloseFd(errPipe[0]); CloseFd(errPipe[1]);
        if (calls.ended) calls.ended("Failed to fork process");
        return;
    }

    if (child == 0) {
        ::setpgid(0, 0);
        ::dup2(inPipe[0], STDIN_FILENO);
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(inPipe[0]); ::close(inPipe[1]);
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        if (!dirStr.empty() && ::chdir(dirStr.c_str()) != 0) _exit(126);

        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : launch.arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(progStr.c_str(), argv.data());
        _exit(127);
    }

    CloseFd(inPipe[0]);
    CloseFd(outPipe[1]);
    CloseFd(errPipe[1]);
    SetNonBlocking(outPipe[0]);
    SetNonBlocking(errPipe[0]);
    state->pid = static_cast<unsigned long>(child);
    {
        const std::scoped_lock lock(state->mutex);
        state->inFd = inPipe[1];
    }

    std::string lastError;
    std::string errBuf;
    char buf[4096];

    while (!state->ending && (outPipe[0] >= 0 || errPipe[0] >= 0)) {
        // Flush outgoing writes
        {
            std::deque<std::pair<size_t, std::function<std::string()>>> batch;
            {
                const std::scoped_lock lock(state->mutex);
                batch.swap(state->outgoing);
            }
            for (auto& [approx, make] : batch) {
                const std::string data = make ? make() : std::string{};
                state->unsent -= std::min(state->unsent.load(), approx);
                if (state->inFd < 0 || data.empty()) continue;
                size_t sent = 0;
                while (sent < data.size() && !state->ending) {
                    const ssize_t n = ::write(state->inFd, data.data() + sent, data.size() - sent);
                    if (n < 0) {
                        if (errno == EINTR) continue;
                        break;
                    }
                    sent += static_cast<size_t>(n);
                }
            }
            if (state->closeInput && state->inFd >= 0) {
                const std::scoped_lock lock(state->mutex);
                if (state->outgoing.empty()) CloseFd(state->inFd);
            }
        }

        struct pollfd fds[2]{};
        nfds_t nfds = 0;
        if (outPipe[0] >= 0) fds[nfds++] = {outPipe[0], POLLIN, 0};
        if (errPipe[0] >= 0) fds[nfds++] = {errPipe[0], POLLIN, 0};
        if (nfds == 0) break;
        const int ready = ::poll(fds, nfds, 25);
        if (ready < 0 && errno == EINTR) continue;

        if (outPipe[0] >= 0) {
            for (;;) {
                const ssize_t n = ::read(outPipe[0], buf, sizeof(buf));
                if (n > 0) {
                    if (calls.read && !calls.read(std::string_view(buf, static_cast<size_t>(n)))) {
                        state->ending = true;
                        break;
                    }
                } else if (n == 0) {
                    CloseFd(outPipe[0]);
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    CloseFd(outPipe[0]);
                    break;
                }
            }
        }
        if (errPipe[0] >= 0) {
            for (;;) {
                const ssize_t n = ::read(errPipe[0], buf, sizeof(buf));
                if (n > 0) {
                    errBuf.append(buf, static_cast<size_t>(n));
                    size_t nl = 0;
                    while ((nl = errBuf.find('\n')) != std::string::npos) {
                        std::string line = errBuf.substr(0, nl);
                        if (!line.empty() && line.back() == '\r') line.pop_back();
                        if (!line.empty()) lastError = std::move(line);
                        errBuf.erase(0, nl + 1);
                    }
                } else if (n == 0) {
                    CloseFd(errPipe[0]);
                    break;
                } else {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    CloseFd(errPipe[0]);
                    break;
                }
            }
        }
    }

    {
        const std::scoped_lock lock(state->mutex);
        CloseFd(state->inFd);
    }
    CloseFd(outPipe[0]);
    CloseFd(errPipe[0]);

    if (state->ending) ::kill(-child, SIGTERM);
    int status = 0;
    ::waitpid(child, &status, 0);
    if (!errBuf.empty()) lastError = errBuf;
    state->pid = 0;
    if (calls.ended) calls.ended(lastError);
}

void PipedProgram::Write(std::size_t size, std::function<std::string()> make) {
    if (!m_state || m_state->ending) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->unsent += size;
    m_state->outgoing.emplace_back(size, std::move(make));
}

std::size_t PipedProgram::Unsent() const {
    return m_state ? m_state->unsent.load() : 0;
}

void PipedProgram::CloseInput() {
    if (m_state) m_state->closeInput = true;
}

void PipedProgram::End() {
    if (!m_state) return;
    m_state->ending = true;
    const unsigned long p = m_state->pid.load();
    if (p > 0) ::kill(-static_cast<pid_t>(p), SIGTERM);
    if (m_state->runner.joinable()) m_state->runner.join();
    m_state.reset();
}

unsigned long PipedProgram::Id() const {
    return m_state ? m_state->pid.load() : 0;
}

} // namespace next

#endif
