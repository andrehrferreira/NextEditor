#include "platform/piped_program.h"
#include "platform/process.h"
#include "platform/spawn_linux.h"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <deque>
#include <mutex>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace next {
namespace {

constexpr std::size_t kErrorsKept = 2048;
constexpr auto kEndAfterOutput = std::chrono::seconds(2); // that a program without output has to end by itself
constexpr int kBelowUsual = 5;

/// The last line with something in it.
std::string LastLine(std::string_view text) {
    const std::size_t end = text.find_last_not_of(" \t\r\n");
    if (end == std::string_view::npos) return {};
    text = text.substr(0, end + 1);
    const std::size_t start = text.find_last_of("\r\n");
    return std::string(start == std::string_view::npos ? text : text.substr(start + 1));
}

/// What is in a pipe, waiting for it. Nothing at its end.
std::string_view ReadSome(int pipe, std::string& block) {
    ssize_t size = 0;
    while ((size = read(pipe, block.data(), block.size())) < 0 && errno == EINTR) {
    }
    return std::string_view(block).substr(0, static_cast<std::size_t>(std::max<ssize_t>(size, 0)));
}

/// Its code stays there to be taken, so nothing else gets its number yet.
void WaitForEnd(pid_t process) {
    siginfo_t ended{};
    while (waitid(P_PID, static_cast<id_t>(process), &ended, WEXITED | WNOWAIT) < 0 && errno == EINTR) {
    }
}

} // namespace

/// Belongs to the object and to its threads. Who comes last closes nothing: Run closes the pipes when the threads that use them are gone.
struct PipedProgram::State {
    struct Part {
        std::size_t size = 0;
        std::function<std::string()> make;
    };
    mutable std::mutex mutex;
    std::condition_variable hasWork;
    std::deque<Part> parts;
    std::size_t unsent = 0;
    bool closesInput = false;
    bool isEnded = false;
    /// The program, which leads the group of what it starts. 0 when it does not run.
    pid_t id = 0;

    void End() {
        const std::scoped_lock lock(mutex);
        isEnded = true;
        parts.clear();
        unsent = 0;
        if (id) kill(-id, SIGKILL);
        hasWork.notify_all();
    }

    /// The whole life of the thread that writes.
    void WriteParts(int input) {
        std::unique_lock lock(mutex);
        for (;;) {
            hasWork.wait(lock, [&] { return isEnded || closesInput || !parts.empty(); });
            if (isEnded || parts.empty()) break;
            const Part part = std::move(parts.front());
            parts.pop_front();
            lock.unlock();
            const std::string text = part.make();
            bool isTaken = true;
            for (std::size_t at = 0; isTaken && at < text.size();) {
                const ssize_t written = write(input, text.data() + at, text.size() - at);
                if (written > 0) at += static_cast<std::size_t>(written);
                else isTaken = written < 0 && errno == EINTR;
            }
            lock.lock();
            unsent -= std::min(unsent, part.size);
            if (!isTaken) break;
        }
        CloseDescriptor(input);
    }
};

void PipedProgram::Start(Calls calls) {
    m_state = std::make_shared<State>(); // before the thread, whose calls can use this object
    std::thread([state = m_state, calls = std::move(calls)] { Run(state, calls); }).detach();
}

void PipedProgram::Run(const std::shared_ptr<State>& state, const Calls& calls) {
    const Launch launch = calls.find();
    if (!launch.problem.empty()) return calls.ended(launch.problem);
    int childInput = -1, input = -1, output = -1, childOutput = -1, errorPipe = -1, childErrors = -1;
    pid_t process = -1;
    if (OpenPipe(childInput, input) && OpenPipe(output, childOutput) && OpenPipe(errorPipe, childErrors))
        process = StartChild({.program = launch.program, .arguments = launch.arguments, .folder = launch.folder, .variables = LinesOfVariables(OwnVariables()), .input = childInput, .output = childOutput, .errors = childErrors,
                              .hold = [&](pid_t started) {
                                  setpriority(PRIO_PROCESS, static_cast<id_t>(started), kBelowUsual); // its children get the same
                                  const std::scoped_lock lock(state->mutex);
                                  state->id = started;
                                  if (state->isEnded) kill(-started, SIGKILL);
                              }});
    const int problem = errno;
    CloseDescriptor(childInput), CloseDescriptor(childOutput), CloseDescriptor(childErrors);
    if (process < 0) {
        CloseDescriptor(input), CloseDescriptor(output), CloseDescriptor(errorPipe);
        bool isEnded = false;
        {
            const std::scoped_lock lock(state->mutex);
            state->id = 0, isEnded = state->isEnded;
        }
        return calls.ended(isEnded ? "" : std::string("it did not start: ") + std::strerror(problem));
    }
    std::string errors;
    std::thread writer([&] { state->WriteParts(input); });
    std::thread listener([&] {
        std::string block(4096, '\0');
        for (std::string_view read; !(read = ReadSome(errorPipe, block)).empty();) {
            errors.append(read);
            if (errors.size() > kErrorsKept) errors.erase(0, errors.size() - kErrorsKept);
        }
    });
    std::mutex mutex;
    std::condition_variable hasEnded;
    bool isGone = false;
    std::thread reader([&] {
        std::string block(1 << 16, '\0');
        bool isWanted = true;
        for (std::string_view read; isWanted && !(read = ReadSome(output, block)).empty();) isWanted = calls.read(read);
        std::unique_lock lock(mutex);
        if (!isWanted || !hasEnded.wait_for(lock, kEndAfterOutput, [&] { return isGone; })) state->End();
    });
    WaitForEnd(process);
    {
        const std::scoped_lock lock(mutex);
        isGone = true;
    }
    hasEnded.notify_all();
    state->End(); // a child that lives on would hold the pipes open. What the program wrote stays in them to be read
    writer.join();
    listener.join();
    reader.join();
    {
        const std::scoped_lock lock(state->mutex);
        state->id = 0;
    }
    unsigned long code = 0;
    Reap(process, code);
    CloseDescriptor(output), CloseDescriptor(errorPipe);
    calls.ended(LastLine(errors));
}

void PipedProgram::Write(std::size_t size, std::function<std::string()> make) {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    if (m_state->isEnded || m_state->closesInput) return;
    m_state->parts.push_back({size, std::move(make)});
    m_state->unsent += size;
    m_state->hasWork.notify_all();
}

std::size_t PipedProgram::Unsent() const {
    if (!m_state) return 0;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->unsent;
}

void PipedProgram::CloseInput() {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->closesInput = true;
    m_state->hasWork.notify_all();
}

void PipedProgram::End() {
    if (m_state) m_state->End();
}

unsigned long PipedProgram::Id() const {
    if (!m_state) return 0;
    const std::scoped_lock lock(m_state->mutex);
    return static_cast<unsigned long>(m_state->id);
}

} // namespace next
