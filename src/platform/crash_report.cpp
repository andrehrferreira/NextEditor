#include "platform/crash_report.h"
#include "platform/crash_codes.h"
#include "platform/process.h"
#include "platform/secrets.h"
#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <cwchar>
#include <exception>
#include <format>
#include <iterator>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <windows.h>

namespace next {
namespace {

constexpr DWORD kLongestReport = 30000;
/// Stack kept free so that a stack overflow can still be reported.
constexpr ULONG kReservedStack = 64 * 1024;
constexpr std::size_t kCommandSize = 32767, kOpenedSize = 24000; // Windows takes no longer command

// Ready before anything breaks: after a crash nothing here allocates memory.
HANDLE g_log = INVALID_HANDLE_VALUE;
wchar_t g_program[MAX_PATH];
wchar_t g_logPath[MAX_PATH];
/// The folder and the arguments of the editor that opens again, each one in quotes.
wchar_t g_opened[kOpenedSize] = L"\"\"";
wchar_t g_command[kCommandSize];
wchar_t g_hang[MAX_PATH * 3];
bool g_quiet = false;
std::atomic_flag g_broken;
struct Cleared {
    void* data = nullptr;
    std::size_t size = 0;
};
Cleared g_cleared[2];
constexpr unsigned char kZeros[1024] = {};

LONG WINAPI ReportCrash(EXCEPTION_POINTERS* exception) {
    // A C++ exception that nobody catches goes on to std::terminate, which knows its message.
    if (exception->ExceptionRecord->ExceptionCode == kCppThrow) return EXCEPTION_CONTINUE_EXECUTION;
    if (g_broken.test_and_set()) Sleep(INFINITE); // another thread is already being reported
    for (const Cleared& each : g_cleared) // through Windows, which does not break again when the memory is gone
        for (std::size_t at = 0; each.data && at < each.size; at += sizeof kZeros) WriteProcessMemory(GetCurrentProcess(), static_cast<char*>(each.data) + at, kZeros, std::min(sizeof kZeros, each.size - at), nullptr);
    swprintf(g_command, kCommandSize, L"\"%ls\" --crash-report \"%lu %lu %llu %d\" --log \"%ls\" %ls", g_program, GetCurrentProcessId(), GetCurrentThreadId(),
             static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(exception)), g_quiet ? 1 : 0, g_logPath, g_opened);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION reporter{};
    if (CreateProcessW(g_program, g_command, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &reporter)) {
        AllowSetForegroundWindow(reporter.dwProcessId);
        WaitForSingleObject(reporter.hProcess, kLongestReport); // it ends this process when the report is written
    }
    TerminateProcess(GetCurrentProcess(), exception->ExceptionRecord->ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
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
    RaiseException(kUncaughtException, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    std::abort();
}

void ReportAbort(int) { RaiseException(kAborted, EXCEPTION_NONCONTINUABLE, 0, nullptr); }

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

    SYSTEMTIME now;
    GetLocalTime(&now);
    const std::filesystem::path log = folder / "logs" / std::format("editor_{:04}-{:02}-{:02}_{:02}-{:02}-{:02}_{}.log", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, GetCurrentProcessId());
    wcsncpy(g_logPath, log.c_str(), MAX_PATH - 1);
    wcsncpy(g_program, OwnProgram().c_str(), MAX_PATH - 1);
    g_log = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

    SetThreadStackGuarantee([] { static ULONG size = kReservedStack; return &size; }());
    SetUnhandledExceptionFilter(ReportCrash);
    std::set_terminate(ReportException);
    std::signal(SIGABRT, ReportAbort);
}

void OpenAgainAfterCrash(const std::filesystem::path& folder, const std::vector<std::string>& carried) {
    const std::filesystem::path opened = folder.generic_wstring(); // a \ at the end would take the quote after it
    const std::wstring all = CommandLineOf(opened, carried);
    wcsncpy(g_opened, (all.size() < kOpenedSize ? all : CommandLineOf(opened, {})).c_str(), kOpenedSize - 1);
}

void WriteLog(std::string_view level, std::string_view source, std::string_view text) {
    if (g_log == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    const std::string line = std::format("{:02}:{:02}:{:02}.{:03}  {:<7}  {:<9}  {}\r\n", now.wHour, now.wMinute, now.wSecond, now.wMilliseconds, level, source, HideSecrets(text));
    DWORD written = 0;
    WriteFile(g_log, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
}

bool StartHangReport(unsigned long thread, int seconds) {
    if (g_log == INVALID_HANDLE_VALUE) return false;
    swprintf(g_hang, std::size(g_hang), L"\"%ls\" --hang-report \"%lu %lu %d\" --log \"%ls\"", g_program, GetCurrentProcessId(), thread, seconds, g_logPath);
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION reporter{};
    if (!CreateProcessW(g_program, g_hang, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &reporter)) return false;
    CloseHandle(reporter.hThread), CloseHandle(reporter.hProcess);
    return true;
}

void HangOnPurpose(int seconds) {
    const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(seconds) * 1000;
    while (!g_stopsCalling && GetTickCount64() < end) Sleep(100);
}

void CrashOnPurpose(std::string_view kind) {
    if (kind == "exception") throw std::runtime_error("exception on purpose");
    if (kind == "abort") std::abort();
    if (kind == "stack") CallForever(0);
    volatile int* volatile nowhere = nullptr;
    *nowhere = 1;
}

} // namespace next
