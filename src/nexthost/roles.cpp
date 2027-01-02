#include "nexthost/roles.h"
#include "remote/channel.h"
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#ifdef _WIN32
#include <windows.h>

#include <shellapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#else
#include "platform/files.h"
#include "platform/programs.h"
#include <csignal>
#include <cstdint>
#include <fstream>
#include <sstream>
#endif

namespace next {
namespace {

#ifdef _WIN32
/// Name in the headers of the driver kit, which are not here.
constexpr auto kProcessCommandLine = static_cast<PROCESSINFOCLASS>(60);
#endif
/// A chain of parents longer than this is a mistake.
constexpr int kMostParents = 32;

/// The arguments that a process was started with, without its program. Nothing when Windows does not tell.
std::optional<std::vector<std::wstring>> ArgumentsOf(unsigned long process) {
#ifdef _WIN32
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
#else
    std::ifstream in(std::filesystem::path("/proc") / std::to_string(process) / "cmdline", std::ios::binary);
    if (!in) return std::nullopt;
    std::string raw((std::istreambuf_iterator<char>(in)), {});
    std::vector<std::wstring> arguments;
    size_t start = 0;
    bool first = true;
    while (start < raw.size()) {
        const size_t end = raw.find('\0', start);
        const std::string part = raw.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!first && !part.empty()) arguments.push_back(PathFrom(part).wstring());
        first = false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return arguments;
#endif
}

/// When a process began, 0 when it ended.
unsigned long long StartOf(unsigned long process) {
#ifdef _WIN32
    const HANDLE opened = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process);
    FILETIME start{}, unused{};
    if (opened) GetProcessTimes(opened, &start, &unused, &unused, &unused), CloseHandle(opened);
    return (static_cast<unsigned long long>(start.dwHighDateTime) << 32) | start.dwLowDateTime;
#else
    for (const Program& p : ReadPrograms())
        if (p.id == process) return p.born;
    return 0;
#endif
}

std::map<unsigned long, unsigned long> Parents() {
    std::map<unsigned long, unsigned long> parents;
#ifdef _WIN32
    const HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    for (BOOL more = Process32FirstW(list, &entry); more; more = Process32NextW(list, &entry)) parents[entry.th32ProcessID] = entry.th32ParentProcessID;
    CloseHandle(list);
#else
    for (const Program& p : ReadPrograms()) parents[p.id] = p.parent;
#endif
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
#ifdef _WIN32
    for (const Trusted& each : m_trusted) CloseHandle(each.handle);
#endif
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
#ifdef _WIN32
    if (const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, process)) m_trusted.push_back({process, role, handle});
#else
    if (process > 0 && ::kill(static_cast<pid_t>(process), 0) == 0) m_trusted.push_back({process, role, reinterpret_cast<void*>(static_cast<intptr_t>(process))});
#endif
}

void RoleBook::LookAtEnded() {
#ifdef _WIN32
    std::erase_if(m_trusted, [](const Trusted& each) { return WaitForSingleObject(each.handle, 0) != WAIT_TIMEOUT && (CloseHandle(each.handle), true); });
#else
    std::erase_if(m_trusted, [](const Trusted& each) { return each.process == 0 || ::kill(static_cast<pid_t>(each.process), 0) != 0; });
#endif
}

} // namespace next
