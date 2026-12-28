#include "platform/programs.h"
#include <format>
#include <windows.h>

#include <winternl.h>

namespace next {
namespace {

constexpr ULONG kFirstSize = 1 << 20;
constexpr NTSTATUS kTooSmall = static_cast<NTSTATUS>(0xC0000004);
constexpr auto kCommandLine = static_cast<PROCESSINFOCLASS>(60);
constexpr double kSecond = 1e7; // Windows counts in units of 100 nanoseconds

// winternl.h leaves out most of the fields of both, which are the same since Windows Vista.
struct ThreadEntry {
    LARGE_INTEGER kernel, user, born;
    ULONG waited;
    void* start;
    HANDLE process, id;
    LONG priority, base;
    ULONG switches, state, reason;
};
struct ProgramEntry {
    ULONG next, threads;
    LARGE_INTEGER workingPrivate;
    ULONG hardFaults, mostThreads;
    ULONGLONG cycles;
    LARGE_INTEGER born, user, kernel;
    UNICODE_STRING name;
    LONG priority;
    HANDLE id, parent;
    ULONG handles, session;
    ULONG_PTR key;
    SIZE_T peakAddresses, addresses;
    ULONG faults;
    SIZE_T peakWorking, working, peakPaged, paged, peakNonPaged, nonPaged, promised, peakPromised, privatePages;
    LARGE_INTEGER transfers[6];
};
static_assert(sizeof(ThreadEntry) == 80 && sizeof(ProgramEntry) == 256);

/// KTHREAD_STATE and KWAIT_REASON of Windows, the ones that say something about a program that stands still.
enum State : ULONG { kReady = 1, kRunning = 2, kStandby = 3, kWaiting = 5, kDeferredReady = 7 };
enum Reason : ULONG { kFreePage = 1, kPageIn = 2, kSuspended = 5, kAnswer = 17, kVirtualMemory = 18, kPageOut = 19 };

std::string StateOf(const ProgramEntry& entry) {
    const auto* const threads = reinterpret_cast<const ThreadEntry*>(&entry + 1);
    int running = 0, ready = 0, memory = 0, answer = 0;
    ULONG suspended = 0;
    for (ULONG i = 0; i < entry.threads; ++i) {
        const ThreadEntry& each = threads[i];
        running += each.state == kRunning;
        ready += each.state == kReady || each.state == kStandby || each.state == kDeferredReady;
        if (each.state != kWaiting) continue;
        suspended += each.reason == kSuspended;
        memory += each.reason == kFreePage || each.reason == kPageIn || each.reason == kVirtualMemory || each.reason == kPageOut;
        answer += each.reason == kAnswer;
    }
    if (suspended && suspended == entry.threads) return "suspended";
    std::string text;
    const auto add = [&](int count, const char* what) {
        if (count) text += std::format("{}{} {}", text.empty() ? "" : ", ", count, what);
    };
    add(running, "run"), add(ready, "wait for a processor"), add(memory, "wait for memory from the disk"), add(answer, "wait for another program");
    return text;
}

} // namespace

std::string Utf8(std::wstring_view text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), size, nullptr, nullptr);
    return result;
}

std::vector<Program> ReadPrograms() {
    std::vector<unsigned char> memory(kFirstSize);
    ULONG needed = 0;
    NTSTATUS status = kTooSmall;
    while ((status = NtQuerySystemInformation(SystemProcessInformation, memory.data(), static_cast<ULONG>(memory.size()), &needed)) == kTooSmall) memory.resize(needed + kFirstSize / 4); // more may start meanwhile
    std::vector<Program> programs;
    if (status < 0) return programs;
    for (const unsigned char* at = memory.data();;) {
        const auto& entry = *reinterpret_cast<const ProgramEntry*>(at);
        if (entry.id) // 0 counts the time in which nothing runs
            programs.push_back({static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(entry.id)), static_cast<unsigned long>(reinterpret_cast<ULONG_PTR>(entry.parent)),
                                Utf8({entry.name.Buffer, entry.name.Length / sizeof(wchar_t)}), static_cast<double>(entry.user.QuadPart + entry.kernel.QuadPart) / kSecond, entry.promised, entry.threads, StateOf(entry)});
        if (!entry.next) return programs;
        at += entry.next;
    }
}

std::string CommandOf(void* process) {
    ULONG size = 0;
    NtQueryInformationProcess(process, kCommandLine, nullptr, 0, &size);
    std::vector<unsigned char> memory(size + sizeof(UNICODE_STRING));
    if (!size || NtQueryInformationProcess(process, kCommandLine, memory.data(), static_cast<ULONG>(memory.size()), &size) < 0) return "";
    const auto& line = *reinterpret_cast<const UNICODE_STRING*>(memory.data());
    return Utf8({line.Buffer, line.Length / sizeof(wchar_t)});
}

unsigned long ParentOf(void* process) {
    PROCESS_BASIC_INFORMATION basic{};
    if (NtQueryInformationProcess(process, ProcessBasicInformation, &basic, sizeof basic, nullptr) < 0) return 0;
    return static_cast<unsigned long>(basic.InheritedFromUniqueProcessId);
}

} // namespace next
