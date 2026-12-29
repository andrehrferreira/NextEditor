#include "platform/crash_codes.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/programs.h"
#include "platform/reports.h"
#include "platform/windows_log.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <vector>
#include <windows.h>

#include <dbghelp.h>
#include <tlhelp32.h>

namespace next {
namespace {

constexpr std::size_t kShownCalls = 64;
/// Enough for a stack of 1 MB that is full.
constexpr int kDeepestStack = 100000;
constexpr std::size_t kMostThreads = 64;
constexpr int kShownBusy = 25, kShownLarge = 10;
constexpr DWORD kMeasured = 1000; // milliseconds
constexpr DWORD kLongestEnd = 5000; // milliseconds that a broken program has to be gone, which takes long on a full computer
constexpr std::size_t kLongestName = 1024;
constexpr std::size_t kVersionNumbers = 40; // in the version resource, after its sizes and its name

/// The process that broke, stopped in its handler and waiting for the report.
struct Broken {
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    DWORD processId = 0;
    DWORD threadId = 0;
    unsigned long long pointers = 0;
    int quiet = 0;
    EXCEPTION_RECORD record{};
    CONTEXT context{};

    template <typename T>
    bool Read(const void* from, T& into) const { return ReadProcessMemory(process, from, &into, sizeof into, nullptr); }

    bool Open(const std::string& request) {
        if (std::sscanf(request.c_str(), "%lu %lu %llu %d", &processId, &threadId, &pointers, &quiet) != 4) return false;
        process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, processId);
        thread = OpenThread(THREAD_ALL_ACCESS, FALSE, threadId);
        EXCEPTION_POINTERS exception{};
        return process && thread && Read(reinterpret_cast<const void*>(static_cast<ULONG_PTR>(pointers)), exception) && Read(exception.ExceptionRecord, record) && Read(exception.ContextRecord, context);
    }
};

std::string WhatHappened(const EXCEPTION_RECORD& record) {
    switch (record.ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION: {
        const ULONG_PTR kind = record.ExceptionInformation[0];
        return std::format("{} memory that is not there, at address 0x{:X} (access violation)", kind == 0 ? "Read" : kind == 1 ? "Wrote to" : "Ran", record.ExceptionInformation[1]);
    }
    case EXCEPTION_STACK_OVERFLOW: return "A function called itself without end (stack overflow)";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "Division by zero";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "Code that should never run was reached (illegal instruction)";
    case kUncaughtException: return "C++ exception that nobody caught, its message is at the end of the log";
    case kAborted: return "The program gave up (abort)";
    default: return std::format("Exception 0x{:08X}", record.ExceptionCode);
    }
}

/// "next::CodeEditor::Draw  (editor_code.cpp:104)", or the module and the offset when there are no symbols.
std::string NameOf(HANDLE process, DWORD64 address) {
    alignas(SYMBOL_INFO) char memory[sizeof(SYMBOL_INFO) + kLongestName] = {};
    auto& symbol = *reinterpret_cast<SYMBOL_INFO*>(memory);
    symbol.SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol.MaxNameLen = kLongestName - 1;
    IMAGEHLP_MODULE64 module{};
    module.SizeOfStruct = sizeof module;
    const bool hasModule = SymGetModuleInfo64(process, address, &module);
    DWORD64 offset = 0;
    const char* program = module.ModuleName; // the array would be written with the zeros after its text
    if (!SymFromAddr(process, address, &offset, &symbol)) return hasModule ? std::format("{} + 0x{:X}", program, address - module.BaseOfImage) : std::format("0x{:X}", address);
    const char* name = symbol.Name; // the member is declared as an array of one letter
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof line;
    DWORD column = 0;
    if (!SymGetLineFromAddr64(process, address, &column, &line)) return std::format("{}  ({})", name, hasModule ? program : "?");
    return std::format("{}  ({}:{})", name, std::filesystem::path(line.FileName).filename().string(), line.LineNumber);
}

/// What dbghelp knows about the process, from here to the end of the block.
class Symbols {
public:
    explicit Symbols(HANDLE process) : m_process(process) {
        SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
        // Only the folder of the program, so that Windows never looks for symbols on the network.
        SymInitialize(process, OwnProgram().parent_path().string().c_str(), TRUE);
    }
    ~Symbols() { SymCleanup(m_process); }
    Symbols(const Symbols&) = delete;
    Symbols& operator=(const Symbols&) = delete;

private:
    HANDLE m_process;
};

/// One function that is waiting for the one before it, and how often it is there one after the other.
struct Call {
    DWORD64 address = 0;
    int repeated = 0;
};

std::vector<Call> ReadStack(HANDLE process, HANDLE thread, CONTEXT context) {
    STACKFRAME64 frame{};
    frame.AddrPC = {context.Rip, 0, AddrModeFlat};
    frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
    frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
    std::vector<Call> stack;
    for (int depth = 0; depth < kDeepestStack; ++depth) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || !frame.AddrPC.Offset) break;
        if (!stack.empty() && frame.AddrPC.Offset == stack.back().address) {
            ++stack.back().repeated;
            continue;
        }
        if (stack.size() == kShownCalls) break;
        stack.push_back({frame.AddrPC.Offset});
    }
    return stack;
}

std::vector<std::string> NamesOf(HANDLE process, const std::vector<Call>& stack) {
    std::vector<std::string> names;
    for (const Call& call : stack) {
        names.push_back(NameOf(process, call.address - (names.empty() ? 0 : 1))); // a return address is one past its call
        if (call.repeated) names.back() += std::format("  and {} times more", call.repeated);
    }
    return names;
}

std::string ListOf(const std::vector<std::string>& stack) {
    std::string text;
    for (std::size_t i = 0; i < stack.size(); ++i) text += std::format("  {:>2}  {}\n", i, stack[i]);
    return text;
}

/// The first function of the editor itself, because the libraries only show where the mistake was noticed.
std::string WhereItBroke(const std::vector<std::string>& stack) {
    for (const std::string& name : stack)
        if (name.starts_with("next::") && !name.contains("ReportException") && !name.contains("ReportAbort")) return name;
    return stack.empty() ? "unknown" : stack.front();
}

/// The calls of each thread, without the values that are between them. The other kinds have pieces of the memory, and there can be
/// text of a file, a message or a password in those.
void WriteDump(HANDLE process, DWORD processId, const std::filesystem::path& path, MINIDUMP_EXCEPTION_INFORMATION* exception) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    MiniDumpWriteDump(process, processId, file, static_cast<MINIDUMP_TYPE>(MiniDumpFilterMemory | MiniDumpFilterModulePaths | MiniDumpWithThreadInfo), exception, nullptr, nullptr);
    CloseHandle(file);
}

/// "0.1.0". An installed editor has no names for its places, and this says in which release they are (scripts/read_crash.py).
std::string OwnVersion() {
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
    const HGLOBAL loaded = found ? LoadResource(nullptr, found) : nullptr;
    if (!loaded) return "unknown";
    const auto& version = *reinterpret_cast<const VS_FIXEDFILEINFO*>(static_cast<const char*>(LockResource(loaded)) + kVersionNumbers);
    return std::format("{}.{}.{}", HIWORD(version.dwFileVersionMS), LOWORD(version.dwFileVersionMS), HIWORD(version.dwFileVersionLS));
}

/// The first lines, which ReadCrashSummary reads.
std::string TopOf(const std::string& what, const std::string& where, const std::string& when) { return std::format("NextEditor, crash report\n\n{}{}\n{}{}\nWhen:    {}\nVersion: {}\n", kWhat, what, kWhere, where, when.substr(0, 19), OwnVersion()); }

/// What every report has: the recorder, the log and the dump. Called after crash.txt is there.
void Finish(const std::filesystem::path& folder, const std::filesystem::path& log, DWORD process, const std::vector<std::string>& recorded) {
    CopyRecorder(folder, process, recorded);
    CopyLog(folder, log);
}

/// The threads of a process that goes on running, the first one before the others. Each one stands still only while it is read.
std::string ThreadsOf(HANDLE process, DWORD processId, DWORD first, std::string& where) {
    std::vector<DWORD> ids{first};
    const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 entry{};
    entry.dwSize = sizeof entry;
    for (BOOL isThere = Thread32First(all, &entry); isThere && ids.size() < kMostThreads; isThere = Thread32Next(all, &entry))
        if (entry.th32OwnerProcessID == processId && entry.th32ThreadID != first) ids.push_back(entry.th32ThreadID);
    CloseHandle(all);
    std::string text;
    for (const DWORD id : ids) {
        const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, id);
        if (!thread) continue; // it ended
        std::vector<Call> stack;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
            if (GetThreadContext(thread, &context)) stack = ReadStack(process, thread, context);
            ResumeThread(thread);
        }
        CloseHandle(thread);
        const std::vector<std::string> names = NamesOf(process, stack);
        if (id == first) where = WhereItBroke(names);
        text += std::format("\n{} {}, calls from the last one to the first\n{}", id == first ? "The thread of the window," : "Thread", id, ListOf(names));
    }
    return text;
}

/// What runs on the computer, by its name and never with its line: first what works most in a second, then what has most memory.
std::string RunningPrograms() {
    std::map<unsigned long, double> before;
    for (const Program& each : ReadPrograms()) before[each.id] = each.worked;
    Sleep(kMeasured);
    std::vector<Program> programs = ReadPrograms();
    for (Program& each : programs) {
        const auto known = before.find(each.id);
        each.worked = known == before.end() ? 0 : std::max(0.0, each.worked - known->second);
    }
    std::string text = std::format("\nPrograms that run, {} (seconds of processor in the last second, memory, threads)\n", programs.size());
    const auto show = [&](auto from, auto to) {
        for (; from != to; ++from) text += std::format("  {:<32} {:>6}  {:>5.2f} s  {:>7.0f} MB  {:>4}  {}\n", from->name, from->id, from->worked, static_cast<double>(from->memory) / (1 << 20), from->threads, from->state);
    };
    const auto busy = std::ranges::next(programs.begin(), kShownBusy, programs.end());
    std::ranges::partial_sort(programs, busy, std::greater{}, &Program::worked);
    show(programs.begin(), busy);
    const auto large = std::ranges::next(busy, kShownLarge, programs.end());
    std::ranges::partial_sort(busy, large, programs.end(), std::greater{}, &Program::memory);
    show(busy, large);
    return text;
}

/// Returns false when the person does not want it.
bool OfferToOpenAgain(const std::filesystem::path& folder, const std::string& where, const std::filesystem::path& opened, std::vector<std::string> arguments) {
    const std::wstring text = L"The editor closed because of an error in\n" + std::wstring(where.begin(), where.end()) + L"\n\nThe report and the log are in\n" + folder.wstring() + L"\n\nOpen the editor again?";
    if (MessageBoxW(nullptr, text.c_str(), L"NextEditor", MB_YESNO | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST) != IDYES) return false;
    arguments.insert(arguments.end(), {"--after-crash", PathText(folder)});
    if (!opened.empty()) arguments.push_back(PathText(opened));
    OpenProgram(OwnProgram(), arguments);
    return true;
}

} // namespace

int WriteCrashReport(const std::string& request, const std::filesystem::path& log, const std::filesystem::path& opened, const std::vector<std::string>& carried) {
    Broken broken;
    if (!broken.Open(request)) return EXIT_FAILURE;
    const std::string now = TimeText();
    const std::filesystem::path reports = log.parent_path().parent_path(), folder = ReportFolder(reports, broken.processId, now);
    std::vector<std::string> stack;
    {
        const Symbols symbols(broken.process);
        stack = NamesOf(broken.process, ReadStack(broken.process, broken.thread, broken.context));
    }
    const std::string where = WhereItBroke(stack);
    const std::vector<std::string> recorded = LinesOfWindow(reports, broken.processId);
    WriteWhole(folder / "crash.txt", TopOf(WhatHappened(broken.record), where, now) + "\nCalls, from the last one to the first\n" + ListOf(stack) + EndOfLog(log) + TextOfRecorder(recorded));
    MINIDUMP_EXCEPTION_INFORMATION exception{broken.threadId, reinterpret_cast<EXCEPTION_POINTERS*>(static_cast<ULONG_PTR>(broken.pointers)), TRUE};
    WriteDump(broken.process, broken.processId, folder / "crash.dmp", &exception);
    Finish(folder, log, broken.processId, recorded);
    KeepNewestReports(reports);
    TerminateProcess(broken.process, broken.record.ExceptionCode); // its frozen window goes away before the question
    WaitForSingleObject(broken.process, kLongestEnd); // and a window that opens now does not take it for one that is still open
    return broken.quiet || OfferToOpenAgain(folder, where, opened, carried) ? EXIT_SUCCESS : kStaysClosed;
}

int WriteHangReport(const std::string& request, const std::filesystem::path& log) {
    DWORD processId = 0, threadId = 0;
    int seconds = 0;
    if (std::sscanf(request.c_str(), "%lu %lu %d", &processId, &threadId, &seconds) != 3) return EXIT_FAILURE;
    const HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE, FALSE, processId);
    if (!process) return EXIT_FAILURE;
    const std::string now = TimeText(), what = std::format("{} for {} s", kStopped, seconds);
    const std::filesystem::path reports = log.parent_path().parent_path(), folder = ReportFolder(reports, processId, now);
    std::vector<std::string> recorded = LinesOfWindow(reports, processId);
    // First without the calls, because to read them can take long on a computer that hangs, or never end.
    WriteWhole(folder / "crash.txt", TopOf(what, "unknown, the calls were not read", now) + EndOfLog(log) + TextOfRecorder(recorded));
    std::string where = "unknown", threads;
    {
        const Symbols symbols(process);
        threads = ThreadsOf(process, processId, threadId, where);
    }
    const std::string programs = RunningPrograms();
    // Read again: the window writes that it hangs on other threads, only after it started this program.
    recorded = LinesOfWindow(reports, processId);
    WriteWhole(folder / "crash.txt", TopOf(what, where, now) + threads + programs + EndOfLog(log) + TextOfRecorder(recorded));
    WriteDump(process, processId, folder / "crash.dmp", nullptr);
    Finish(folder, log, processId, recorded);
    CloseHandle(process);
    KeepNewestReports(reports);
    return EXIT_SUCCESS;
}

} // namespace next
