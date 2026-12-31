#include "platform/programs.h"
#include "platform/process.h"
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <format>
#include <utility>
#include <windows.h>

#include <winternl.h>

namespace next {
namespace {

constexpr ULONG kFirstSize = 1 << 20;
constexpr NTSTATUS kTooSmall = static_cast<NTSTATUS>(0xC0000004);
constexpr auto kCommandLine = static_cast<PROCESSINFOCLASS>(60);
constexpr std::size_t kMostPrograms = 4096;
constexpr DWORD kLookEvery = 10; // milliseconds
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

/// Windows has no call for the folder of another program, so this reads it where that program keeps it.
/// @ref Microsoft "PEB structure" and "RTL_USER_PROCESS_PARAMETERS structure"
std::filesystem::path FolderOf(HANDLE process) {
    constexpr std::size_t kFolder = 0x38; // CurrentDirectory.DosPath of the parameters, in a program of 64 bits
    const auto read = [&](const void* from, void* to, std::size_t size) {
        SIZE_T done = 0;
        return ReadProcessMemory(process, from, to, size, &done) && done == size;
    };
    PROCESS_BASIC_INFORMATION basic{};
    const unsigned char* parameters = nullptr;
    UNICODE_STRING text{};
    if (NtQueryInformationProcess(process, ProcessBasicInformation, &basic, sizeof basic, nullptr) < 0 || !basic.PebBaseAddress) return {};
    if (!read(reinterpret_cast<const unsigned char*>(basic.PebBaseAddress) + offsetof(PEB, ProcessParameters), static_cast<void*>(&parameters), sizeof parameters) || !read(parameters + kFolder, &text, sizeof text)) return {};
    std::wstring folder(text.Length / sizeof(wchar_t), L'\0');
    if (!read(text.Buffer, folder.data(), text.Length) || folder.starts_with(L"\\\\?\\") || folder.starts_with(L"\\\\.\\")) return {}; // such as /proc in bash
    while (folder.size() > 3 && folder.ends_with(L'\\')) folder.pop_back();
    return folder;
}

HANDLE OpenToRead(unsigned long program) { return OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, program); }

} // namespace

FolderOfShell::~FolderOfShell() {
    if (m_child) CloseHandle(m_child);
}

std::filesystem::path FolderOfShell::Read(unsigned long shell, bool ofChild) {
    if (!shell) return {};
    if (!ofChild) {
        const HANDLE process = OpenToRead(shell);
        if (!process) return {};
        std::filesystem::path folder = FolderOf(process);
        CloseHandle(process);
        return folder;
    }
    if (m_child && WaitForSingleObject(m_child, 0) != WAIT_TIMEOUT) CloseHandle(std::exchange(m_child, nullptr));
    if (!m_child) {
        const std::vector<Program> programs = ReadPrograms();
        const auto own = std::ranges::find(programs, shell, &Program::id);
        const auto found = std::ranges::find_if(programs, [&](const Program& each) { return own != programs.end() && each.parent == shell && _stricmp(each.name.c_str(), own->name.c_str()) == 0; });
        if (found != programs.end()) m_child = OpenToRead(found->id);
    }
    return m_child ? FolderOf(m_child) : std::filesystem::path();
}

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
                                Utf8({entry.name.Buffer, entry.name.Length / sizeof(wchar_t)}), static_cast<double>(entry.user.QuadPart + entry.kernel.QuadPart) / kSecond, entry.promised, entry.threads, StateOf(entry), static_cast<unsigned long long>(entry.born.QuadPart)});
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

std::set<unsigned long> ProgramsIn(void* job) {
    std::vector<unsigned char> memory(sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST) + kMostPrograms * sizeof(ULONG_PTR));
    auto& list = *reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(memory.data());
    if (!job || !QueryInformationJobObject(job, JobObjectBasicProcessIdList, &list, static_cast<DWORD>(memory.size()), nullptr)) return {};
    return {list.ProcessIdList, list.ProcessIdList + list.NumberOfProcessIdsInList};
}

int ProgramCountIn(void* job) {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION now{};
    return job && QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &now, sizeof now, nullptr) ? static_cast<int>(now.ActiveProcesses) : 0;
}

float WorkOfThread() {
    FILETIME unused, kernel{}, user{};
    GetThreadTimes(GetCurrentThread(), &unused, &unused, &kernel, &user);
    const auto ticks = [](const FILETIME& time) { return static_cast<uint64_t>(time.dwHighDateTime) << 32 | time.dwLowDateTime; };
    return static_cast<float>(ticks(kernel) + ticks(user)) / 10000;
}

double SecondsToRun(const std::filesystem::path& program, const std::vector<std::string>& arguments, double longest) {
    ChildProcess child;
    const auto start = std::chrono::steady_clock::now();
    const auto passed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    if (!child.StartWithChildren(program, arguments)) return -1;
    while (child.IsRunning()) {
        if (passed() > longest) return longest;
        Sleep(kLookEvery);
    }
    return passed();
}

} // namespace next
