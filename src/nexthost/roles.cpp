#include "nexthost/roles.h"
#include "remote/channel.h"
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <windows.h>

#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>

namespace next {
namespace {

/// Name in the headers of the driver kit, which are not here.
constexpr auto kProcessCommandLine = static_cast<PROCESSINFOCLASS>(60);
/// A chain of parents longer than this is a mistake.
constexpr int kMostParents = 32;

/// The arguments that a process was started with, without its program. Nothing when Windows does not tell.
std::optional<std::vector<std::wstring>> ArgumentsOf(unsigned long process) {
    const HANDLE opened = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    if (!opened) return std::nullopt;
    ULONG size = 0;
    NtQueryInformationProcess(opened, kProcessCommandLine, nullptr, 0, &size);
    std::vector<UNICODE_STRING> storage(size / sizeof(UNICODE_STRING) + 1);
    const NTSTATUS status = NtQueryInformationProcess(opened, kProcessCommandLine, storage.data(), size, &size);
    CloseHandle(opened);
    if (status < 0 || !storage.front().Buffer) return std::nullopt;
    const std::wstring line(storage.front().Buffer, storage.front().Length / sizeof(wchar_t));
    std::vector<std::wstring> arguments;
    int count = 0;
    wchar_t** values = CommandLineToArgvW(line.c_str(), &count);
    for (int i = 1; i < count; ++i) arguments.emplace_back(values[i]);
    LocalFree(values);
    return arguments;
}

/// When a process began, 0 when it ended.
unsigned long long StartOf(unsigned long process) {
    const HANDLE opened = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    FILETIME start{}, unused{};
    if (opened) GetProcessTimes(opened, &start, &unused, &unused, &unused), CloseHandle(opened);
    return (static_cast<unsigned long long>(start.dwHighDateTime) << 32) | start.dwLowDateTime;
}

std::map<unsigned long, unsigned long> Parents() {
    std::map<unsigned long, unsigned long> parents;
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(list, &entry); more; more = Process32NextW(list, &entry)) parents[entry.th32ProcessID] = entry.th32ParentProcessID;
    CloseHandle(list);
    return parents;
}

} // namespace

const char* NameOf(HostRole role) {
    switch (role) {
    case HostRole::Window: return "window";
    case HostRole::Bar: return "bar";
    case HostRole::Assistant: return "assistant";
    case HostRole::Agent: break;
    }
    return "agent";
}

RoleBook::~RoleBook() {
    for (const Trusted& each : m_trusted) CloseHandle(each.handle);
}

HostRole RoleBook::RoleOf(unsigned long process) const {
    std::error_code problem;
    if (const std::filesystem::path program = ProgramOf(process); !program.empty() && !m_editor.empty() && std::filesystem::equivalent(program, m_editor, problem)) {
        const std::optional<std::vector<std::wstring>> arguments = ArgumentsOf(process);
        const auto has = [&](const wchar_t* name) { return arguments && std::ranges::contains(*arguments, name); };
        // One that an agent opened for itself, or that plays steps, is not in the hands of the person.
        const bool isHidden = !arguments || has(L"--hidden") || has(L"--step");
        if (!isHidden || m_takesHidden) return has(L"--bar") ? HostRole::Bar : HostRole::Window;
    }
    if (m_trusted.empty()) return HostRole::Agent;
    const std::map<unsigned long, unsigned long> parents = Parents();
    for (int i = 0; process && i < kMostParents; ++i) {
        if (const auto found = std::ranges::find(m_trusted, process, &Trusted::process); found != m_trusted.end()) return found->role;
        const auto parent = parents.find(process);
        // The number of a parent that ended may be of another program now, which began later than its child.
        process = parent == parents.end() || StartOf(parent->second) > StartOf(process) ? 0 : parent->second;
    }
    return HostRole::Agent;
}

void RoleBook::Trust(unsigned long process, HostRole role) {
    if (const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, process)) m_trusted.push_back({process, role, handle});
}

void RoleBook::LookAtEnded() {
    std::erase_if(m_trusted, [](const Trusted& each) { return WaitForSingleObject(each.handle, 0) != WAIT_TIMEOUT && (CloseHandle(each.handle), true); });
}

} // namespace next
