#include "platform/crash_report.h"
#include "platform/procfs_linux.h"
#include "platform/secrets.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <fcntl.h>
#include <format>
#include <linux/limits.h>
#include <setjmp.h>
#include <signal.h>
#include <stdexcept>
#include <sys/uio.h>
#include <sys/wait.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>

namespace next {
namespace {

constexpr unsigned kLongestReport = 30; // seconds
constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
/// Enough for a stack of 8 MB that is full.
constexpr int kDeepestStack = 100000;
constexpr int kMostCalls = 64;
/// A fault this near to the stack pointer is a stack that has no room left.
constexpr uintptr_t kNearStack = 64 * 1024;

// Ready before anything breaks: after a crash nothing here allocates memory.
int g_log = -1;
int g_zeros = -1;
char g_program[PATH_MAX];
char g_logPath[PATH_MAX];
/// Arguments of the process that writes the report. The request is the one at kRequest.
constexpr int kRequest = 2;
std::atomic<char**> g_arguments{nullptr};
char g_request[4096];
bool g_quiet = false;
std::atomic_flag g_broken;
std::atomic<bool> g_uncaught{false};
struct Cleared {
    void* data = nullptr;
    std::size_t size = 0;
};
Cleared g_cleared[2];
/// Of the thread of the window. Another thread reports on its own stack, so a stack overflow is only caught in this one.
alignas(16) char g_stack[256 * 1024];

/// One call of the stack, and how many times more it came right after itself.
struct Call {
    uintptr_t address;
    int repeated;
};
Call g_calls[kMostCalls];
int g_count = 0;
/// Reading a stack that is broken can break again, and then it stops where it is.
sigjmp_buf g_walk;
std::atomic<pid_t> g_walker{0};

struct Walk {
    uintptr_t broke;
    /// The frames of the handler come first, and are not wanted.
    bool isThere = false;
    int depth = 0;
};

bool Add(uintptr_t address) {
    if (g_count && g_calls[g_count - 1].address == address) ++g_calls[g_count - 1].repeated;
    else if (g_count < kMostCalls) g_calls[g_count++] = {address, 0};
    else return false;
    return true;
}

_Unwind_Reason_Code Step(_Unwind_Context* context, void* data) {
    Walk& walk = *static_cast<Walk*>(data);
    const uintptr_t at = _Unwind_GetIP(context);
    if (++walk.depth > kDeepestStack) return _URC_END_OF_STACK;
    if (!walk.isThere) {
        walk.isThere = at == walk.broke;
        return _URC_NO_REASON;
    }
    if (at && !Add(at - 1)) return _URC_END_OF_STACK; // a return address is one past its call
    return _URC_NO_REASON;
}

/// Text made without the library, which may be what broke.
struct Request {
    size_t size = 0;

    void Letter(char letter) {
        if (size + 1 < sizeof g_request) g_request[size++] = letter;
        g_request[size] = 0;
    }
    void Number(unsigned long long number) {
        char digits[24];
        int count = 0;
        do digits[count++] = static_cast<char>('0' + number % 10);
        while (number /= 10);
        while (count) Letter(digits[--count]);
    }
    void Field(unsigned long long number) {
        Number(number);
        Letter(' ');
    }
};

void UsualSignals() {
    struct sigaction usual{};
    usual.sa_handler = SIG_DFL;
    for (int signal = 1; signal < NSIG; ++signal) sigaction(signal, &usual, nullptr);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, nullptr);
}

void ReportCrash(int signal, siginfo_t* info, void* data) {
    if (g_walker.load() == gettid()) siglongjmp(g_walk, 1); // the stack could not be read further
    if (g_broken.test_and_set())
        while (true) pause(); // another thread is already being reported
    // What is left of this ends the process also when it hangs, such as on a lock that the broken thread holds.
    struct sigaction usual{};
    usual.sa_handler = SIG_DFL;
    sigaction(SIGALRM, &usual, nullptr);
    sigset_t alarmOnly;
    sigemptyset(&alarmOnly);
    sigaddset(&alarmOnly, SIGALRM);
    sigprocmask(SIG_UNBLOCK, &alarmOnly, nullptr);
    alarm(kLongestReport);
    for (const Cleared& each : g_cleared) { // the system writes it, which does not break again when the memory is gone
        for (std::size_t at = 0; each.data && at < each.size;) {
            const ssize_t read = ::read(g_zeros, static_cast<char*>(each.data) + at, each.size - at);
            if (read <= 0) break;
            at += static_cast<size_t>(read);
        }
    }

    const greg_t* const registers = static_cast<ucontext_t*>(data)->uc_mcontext.gregs;
    const auto broke = static_cast<uintptr_t>(registers[REG_RIP]), top = static_cast<uintptr_t>(registers[REG_RSP]);
    const auto address = reinterpret_cast<uintptr_t>(info->si_addr);
    const bool isMemory = signal == SIGSEGV || signal == SIGBUS;
    char access = 'r';
    if (isMemory && registers[REG_ERR] & 2) access = 'w';
    if (isMemory && registers[REG_ERR] & 16) access = 'x';
    if (signal == SIGSEGV && address + kNearStack > top && address < top + kNearStack) access = 's';

    Add(broke);
    g_walker = gettid();
    if (sigsetjmp(g_walk, 1) == 0) {
        Walk walk{broke};
        _Unwind_Backtrace(Step, &walk);
    }
    g_walker = 0;
    // A call to where there is no code leaves nothing to walk with, but the top of the stack says who called.
    if (access == 'x' && g_count == 1) {
        uintptr_t caller = 0;
        const iovec into{&caller, sizeof caller}, from{reinterpret_cast<void*>(top), sizeof caller};
        if (process_vm_readv(getpid(), &into, 1, &from, 1, 0) == static_cast<ssize_t>(sizeof caller) && caller) Add(caller - 1);
    }

    Request request;
    request.Field(static_cast<unsigned long long>(getpid()));
    request.Field(static_cast<unsigned long long>(signal));
    request.Field(static_cast<unsigned long long>(info->si_code > 0 ? info->si_code : 0));
    request.Field(address);
    request.Letter(access), request.Letter(' ');
    request.Field(g_quiet ? 1 : 0);
    request.Field(g_uncaught ? 1 : 0);
    for (int i = 0; i < g_count; ++i) {
        request.Number(g_calls[i].address), request.Letter(':');
        request.Number(static_cast<unsigned long long>(g_calls[i].repeated)), request.Letter(',');
    }

    char** const arguments = g_arguments.load();
    const pid_t reporter = arguments ? _Fork() : -1;
    if (reporter == 0) {
        alarm(0);
        setsid();
        close_range(3, ~0u, 0);
        UsualSignals();
        execve(g_program, arguments, environ);
        _exit(127);
    }
    int status = 0;
    while (reporter > 0 && waitpid(reporter, &status, 0) < 0 && errno == EINTR) { // it ends this process when the report is written
    }
    _exit(128 + signal);
}

[[noreturn]] void ReportException() {
    std::string text = "without a message";
    try {
        if (const std::exception_ptr current = std::current_exception()) std::rethrow_exception(current);
    } catch (const std::exception& problem) {
        text = problem.what();
    } catch (...) {
    }
    WriteLog("error", "Crash", "C++ exception that nobody caught: " + text);
    g_uncaught = true;
    std::abort();
}

/// The arguments of the reporter, kept for as long as the process lives, because a crash may be reading the ones of before.
void Prepare(const std::filesystem::path& opened, const std::vector<std::string>& carried) {
    auto* const texts = new std::vector<std::string>{g_program, "--crash-report", "", "--log", g_logPath, opened.string()};
    texts->insert(texts->end(), carried.begin(), carried.end());
    auto* const pointers = new std::vector<char*>;
    for (std::string& text : *texts) pointers->push_back(text.data());
    (*pointers)[kRequest] = g_request;
    pointers->push_back(nullptr);
    g_arguments = pointers->data();
}

/// Set by nobody, so that the compiler cannot know that the calls never end.
volatile bool g_stopsCalling = false;

int CallForever(int depth) {
    volatile char block[1024] = {};
    block[static_cast<std::size_t>(depth) % sizeof block] = 1;
    return g_stopsCalling ? depth : CallForever(depth + 1) + block[0];
}

} // namespace

void ClearInCrash(int place, void* data, std::size_t size) { g_cleared[place] = {data, size}; }

void StartCrashReports(const std::filesystem::path& folder, bool quiet) {
    g_quiet = quiet;
    std::error_code problem;
    std::filesystem::create_directories(folder / "logs", problem);

    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    const std::filesystem::path log = folder / "logs" / std::format("editor_{:04}-{:02}-{:02}_{:02}-{:02}-{:02}_{}.log", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, getpid());
    std::strncpy(g_logPath, log.c_str(), sizeof g_logPath - 1);
    std::strncpy(g_program, ExeOf(getpid()).c_str(), sizeof g_program - 1);
    g_log = open(g_logPath, O_WRONLY | O_APPEND | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    g_zeros = open("/dev/zero", O_RDONLY | O_CLOEXEC);
    Prepare({}, {});

    const stack_t own{g_stack, 0, sizeof g_stack};
    sigaltstack(&own, nullptr);
    struct sigaction action{};
    action.sa_sigaction = ReportCrash;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER; // another fault while it reads the stack has to arrive
    sigemptyset(&action.sa_mask);
    for (const int signal : kSignals) sigaction(signal, &action, nullptr);
    std::set_terminate(ReportException);
}

void OpenAgainAfterCrash(const std::filesystem::path& folder, const std::vector<std::string>& carried) {
    Prepare(folder, carried);
}

void WriteLog(std::string_view level, std::string_view source, std::string_view text) {
    if (g_log < 0) return;
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(std::chrono::floor<std::chrono::seconds>(now));
    std::tm local{};
    localtime_r(&seconds, &local);
    const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
    const std::string line = std::format("{:02}:{:02}:{:02}.{:03}  {:<7}  {:<9}  {}\n", local.tm_hour, local.tm_min, local.tm_sec, milliseconds, level, source, HideSecrets(text));
    [[maybe_unused]] const ssize_t written = write(g_log, line.data(), line.size()); // a log that cannot be written has nobody to tell
}

/// Nothing writes that report on Linux yet.
bool StartHangReport(unsigned long, int) { return false; }
void HangOnPurpose(int seconds) { std::this_thread::sleep_for(std::chrono::seconds(seconds)); }

void CrashOnPurpose(std::string_view kind) {
    if (kind == "exception") throw std::runtime_error("exception on purpose");
    if (kind == "abort") std::abort();
    if (kind == "stack") CallForever(0);
    volatile int* volatile nowhere = nullptr;
    *nowhere = 1;
}

} // namespace next
