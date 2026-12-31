#include "platform/spawn_linux.h"
#include <cerrno>
#include <deque>
#include <fcntl.h>
#include <future>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace next {
namespace {

/// Descriptors of the two pipes between the editor and a child that is not running its program yet.
constexpr int kReport = 3, kGo = 4;
/// Where the descriptors of a child wait in the editor, out of the way of the places that they take in the child.
constexpr int kOutOfTheWay = 10;

/// What a child says before its program runs.
struct Report {
    enum Kind : int { Process, Ready, Failed };
    int kind = Failed;
    int value = 0;
};

/// The one thread that forks. PR_SET_PDEATHSIG ends a child when the THREAD that forked it ends, and this one lives as long as the
/// editor. It is never joined, so that nothing ends it before the process.
class Spawner {
public:
    Spawner() {
        std::thread([this] { Run(); }).detach();
    }

    int Do(std::packaged_task<int()> task) {
        std::future<int> result = task.get_future();
        {
            const std::scoped_lock lock(m_mutex);
            m_tasks.push_back(std::move(task));
        }
        m_arrived.notify_one();
        return result.get();
    }

private:
    void Run() {
        std::unique_lock lock(m_mutex);
        while (true) {
            m_arrived.wait(lock, [&] { return !m_tasks.empty(); });
            std::packaged_task<int()> task = std::move(m_tasks.front());
            m_tasks.pop_front();
            lock.unlock();
            task();
            lock.lock();
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_arrived;
    std::deque<std::packaged_task<int()>> m_tasks;
};

/// All of it is ready before the fork: after one, a child of a process with threads may not allocate.
struct Plan {
    const char* program;
    char* const* arguments;
    char* const* variables;
    const char* folder;
    int descriptors[3];
    int report, go;
    pid_t editor;
    int endSignal;
    bool isTerminal, isApart;
};

void Say(Report::Kind kind, int value) {
    const Report report{kind, value};
    [[maybe_unused]] const ssize_t written = write(kReport, &report, sizeof report); // one that is gone reads nothing
}

[[noreturn]] void Fail() {
    Say(Report::Failed, errno);
    _exit(127);
}

/// Only calls that are safe after a fork of a process with threads.
[[noreturn]] void RunChild(const Plan& plan) {
    for (int i = 0; i < 3; ++i)
        if (dup2(plan.descriptors[i], i) < 0) _exit(127);
    if (dup3(plan.report, kReport, O_CLOEXEC) < 0 || dup3(plan.go, kGo, O_CLOEXEC) < 0) _exit(127);
    close_range(kGo + 1, ~0u, 0);
    // The editor ignores SIGPIPE, and a program would inherit that.
    struct sigaction usual{};
    usual.sa_handler = SIG_DFL;
    for (int signal = 1; signal < NSIG; ++signal) sigaction(signal, &usual, nullptr);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);

    if (setsid() < 0) Fail();
    if (plan.isApart) {
        const pid_t between = getpid(), apart = _Fork(); // fork would run handlers that may wait for another thread
        if (apart < 0) Fail();
        if (apart > 0) {
            Say(Report::Process, apart);
            _exit(0);
        }
        // Until the one between is gone, the program would look like a child of the editor.
        const timespec shortly{0, 1'000'000};
        while (getppid() == between) nanosleep(&shortly, nullptr);
    } else {
        if (plan.isTerminal && ioctl(0, TIOCSCTTY, 0) < 0) Fail();
        if (plan.endSignal) prctl(PR_SET_PDEATHSIG, plan.endSignal);
        if (getppid() != plan.editor) _exit(127); // it ended before the line above
    }
    if (*plan.folder && chdir(plan.folder) < 0) Fail();
    Say(Report::Ready, 0);
    char go = 0;
    ssize_t read = 0;
    while ((read = ::read(kGo, &go, 1)) < 0 && errno == EINTR) {
    }
    if (read != 1) _exit(127);
    execve(plan.program, plan.arguments, plan.variables);
    Fail();
}

/// A copy above the places of a child, or the descriptor of /dev/null for -1.
int Above(int descriptor) {
    if (descriptor >= 0) return fcntl(descriptor, F_DUPFD_CLOEXEC, kOutOfTheWay);
    int null = open("/dev/null", O_RDWR | O_CLOEXEC);
    const int above = fcntl(null, F_DUPFD_CLOEXEC, kOutOfTheWay);
    CloseDescriptor(null);
    return above;
}

std::vector<char*> Pointers(std::vector<std::string>& texts) {
    std::vector<char*> pointers;
    for (std::string& text : texts) pointers.push_back(text.data());
    pointers.push_back(nullptr);
    return pointers;
}

bool ReadReport(int pipe, Report& report) {
    ssize_t read = 0;
    // The child answers at once, or its end closes the pipe. NOLINTNEXTLINE(clang-analyzer-unix.BlockInCriticalSection)
    while ((read = ::read(pipe, &report, sizeof report)) < 0 && errno == EINTR) {
    }
    return read == sizeof report;
}

} // namespace

bool OpenPipe(int& read, int& write) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) < 0) return false;
    read = ends[0], write = ends[1];
    return true;
}

void CloseDescriptor(int& descriptor) {
    if (descriptor >= 0) close(descriptor);
    descriptor = -1;
}

void DoNotWait(int descriptor) { fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK); }

unsigned long ExitCodeOf(int status) { return static_cast<unsigned long>(WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status)); }

bool Reap(pid_t process, unsigned long& code) {
    int status = 0;
    const pid_t found = waitpid(process, &status, WNOHANG);
    if (found == 0 || (found < 0 && errno == EINTR)) return false;
    code = found == process ? ExitCodeOf(status) : 1;
    return true;
}

void KillAndReap(pid_t process, bool withGroup) {
    kill(withGroup ? -process : process, SIGKILL);
    unsigned long code = 0;
    // One that waits for a disk ends later.
    if (!Reap(process, code)) std::thread([process] {
        while (waitpid(process, nullptr, 0) < 0 && errno == EINTR) {
        }
    }).detach();
}

pid_t StartChild(const ChildStart& start) {
    // A program that left must not end the editor when it writes to it.
    static std::once_flag ignored;
    std::call_once(ignored, [] { std::signal(SIGPIPE, SIG_IGN); });
    static Spawner& spawner = *new Spawner; // outlives every other object

    const std::string program = start.program.string(), folder = start.folder.string();
    std::vector<std::string> arguments = {program};
    arguments.insert(arguments.end(), start.arguments.begin(), start.arguments.end());
    std::vector<std::string> variables = start.variables;
    if (variables.empty())
        for (char** each = environ; *each; ++each) variables.emplace_back(*each);
    const std::vector<char*> argumentPointers = Pointers(arguments), variablePointers = Pointers(variables);

    int report = -1, childReport = -1, childGo = -1, go = -1;
    Plan plan{program.c_str(), argumentPointers.data(), variablePointers.data(), folder.c_str(), {-1, -1, -1}, -1, -1, getpid(), start.endSignal, start.isTerminal, start.isApart};
    int problem = 0;
    pid_t process = -1;
    if (OpenPipe(report, childReport) && OpenPipe(childGo, go)) {
        plan.descriptors[0] = Above(start.input), plan.descriptors[1] = Above(start.output), plan.descriptors[2] = Above(start.errors);
        plan.report = Above(childReport), plan.go = Above(childGo);
        process = spawner.Do(std::packaged_task<int()>([&plan] {
            const pid_t child = fork();
            if (child == 0) RunChild(plan);
            return child < 0 ? -errno : child;
        }));
        if (process < 0) problem = -process, process = -1;
    } else {
        problem = errno;
    }
    for (int& descriptor : plan.descriptors) CloseDescriptor(descriptor);
    CloseDescriptor(plan.report), CloseDescriptor(plan.go);
    CloseDescriptor(childReport), CloseDescriptor(childGo);

    if (process > 0) {
        const pid_t child = process;
        pid_t apart = -1;
        Report said;
        bool isReady = false;
        while (!isReady && ReadReport(report, said)) {
            if (said.kind == Report::Process) apart = said.value;
            else if (said.kind == Report::Ready) isReady = true;
            else problem = said.value;
            if (said.kind == Report::Failed) break;
        }
        if (start.isApart) {
            while (waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
            }
            process = apart;
        }
        if (isReady && process > 0) {
            if (start.hold) start.hold(process);
            [[maybe_unused]] const ssize_t written = write(go, "g", 1);
            // The pipe closes when the program runs.
            if (ReadReport(report, said)) problem = said.value, isReady = false;
        }
        if (!isReady || process <= 0) {
            if (!start.isApart) KillAndReap(child, false);
            process = -1;
        }
    }
    CloseDescriptor(report), CloseDescriptor(go);
    if (process < 0) errno = problem ? problem : ECHILD;
    return process;
}

PipeFeeder::PipeFeeder(int descriptor) : m_descriptor(descriptor) { DoNotWait(descriptor); }

PipeFeeder::~PipeFeeder() {
    {
        const std::scoped_lock lock(m_mutex);
        m_isEnding = true;
    }
    m_arrived.notify_one();
    if (m_thread.joinable()) m_thread.join();
    CloseDescriptor(m_descriptor);
}

void PipeFeeder::Write(std::string_view text) {
    const std::scoped_lock lock(m_mutex);
    if (m_descriptor < 0 || m_closes) return;
    m_waiting += text;
    Push();
    if (m_waiting.empty()) return;
    if (!m_thread.joinable()) m_thread = std::thread([this] { Run(); });
    m_arrived.notify_one();
}

size_t PipeFeeder::Waiting() {
    const std::scoped_lock lock(m_mutex);
    return m_waiting.size();
}

void PipeFeeder::CloseWhenSent() {
    const std::scoped_lock lock(m_mutex);
    m_closes = true;
    if (m_waiting.empty()) CloseDescriptor(m_descriptor);
}

void PipeFeeder::Push() {
    size_t sent = 0;
    while (sent < m_waiting.size()) {
        const ssize_t written = write(m_descriptor, m_waiting.data() + sent, m_waiting.size() - sent);
        if (written >= 0) sent += static_cast<size_t>(written);
        else if (errno == EINTR) continue;
        else {
            if (errno != EAGAIN) sent = m_waiting.size(); // nobody reads it any more
            break;
        }
    }
    m_waiting.erase(0, sent);
    if (m_waiting.empty() && m_closes) CloseDescriptor(m_descriptor);
}

void PipeFeeder::Run() {
    constexpr int kLookEvery = 100; // milliseconds, to notice the end
    std::unique_lock lock(m_mutex);
    while (true) {
        m_arrived.wait(lock, [&] { return m_isEnding || !m_waiting.empty(); });
        if (m_isEnding) return;
        pollfd room{m_descriptor, POLLOUT, 0};
        lock.unlock();
        poll(&room, 1, kLookEvery);
        lock.lock();
        if (m_isEnding) return;
        Push();
    }
}

} // namespace next
