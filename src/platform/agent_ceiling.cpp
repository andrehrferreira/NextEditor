#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/process.h"
#include "platform/processors.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <utility>
#include <vector>
#include <windows.h>

namespace next {
namespace {

constexpr ULONGLONG kMeasureEvery = 2000; // milliseconds
constexpr std::chrono::seconds kFollowEvery{2};
constexpr double kOfTheLimit = 0.95;      // from this part of what they can reach on, it is the limit that holds them
constexpr double kSlower = 4;             // times slower when the guard says so

void PutLimit(HANDLE job, double percent) {
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rate{};
    if (percent > 0) {
        rate.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        rate.CpuRate = static_cast<DWORD>(std::clamp(std::lround(percent * 100), 1L, 10000L)); // of 10000, for all the processors together
    }
    if (!SetInformationJobObject(job, JobObjectCpuRateControlInformation, &rate, sizeof rate))
        WriteLog("warning", "Agent", std::format("Windows did not take the limit of {:g}% for the processor (error {})", percent, GetLastError()));
}

/// The limit that is there now, which another window may have put. 0 is none.
double LimitOf(HANDLE job) {
    JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rate{};
    const bool isRead = QueryInformationJobObject(job, JobObjectCpuRateControlInformation, &rate, sizeof rate, nullptr);
    return isRead && rate.ControlFlags & JOB_OBJECT_CPU_RATE_CONTROL_ENABLE ? rate.CpuRate / 100.0 : 0;
}

using Limits = JOBOBJECT_EXTENDED_LIMIT_INFORMATION;

/// Behind the usual programs, on any processor and with all the memory.
Limits Last(DWORD more, bool isSlow) {
    Limits limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_PRIORITY_CLASS | more;
    limits.BasicLimitInformation.PriorityClass = isSlow ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS;
    return limits;
}

bool Put(HANDLE job, Limits limits) { return SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits); }

Limits LimitsOf(HANDLE job) {
    Limits limits{};
    QueryInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits, nullptr);
    return limits;
}

/// The limit that the person chose, also while the guard gives them a part of it.
double ChosenOf(HANDLE job) { return LimitOf(job) * (LimitsOf(job).BasicLimitInformation.PriorityClass == IDLE_PRIORITY_CLASS ? kSlower : 1); }

const std::vector<Core>& Cores() {
    static const std::vector<Core> cores = CoresOfComputer();
    return cores;
}

/// The processors for the agents when these stay free, and 0 when all of them are, or when Windows counts them in groups, which a job
/// cannot be told.
uint64_t AllBut(uint64_t free) {
    uint64_t all = 0;
    for (const Core& core : Cores()) all |= core.processors;
    return free ? all & ~free : 0;
}

/// Since the last input of the person, in any program. When Windows does not say it, they count as there.
double SecondsOfRest() {
    LASTINPUTINFO last{sizeof last, 0};
    if (!GetLastInputInfo(&last)) return 0;
    const DWORD rest = GetTickCount() - last.dwTime; // right also when the count of Windows began again at 0
    return rest / 1e3;
}

SIZE_T BytesOf(double percent) {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    GlobalMemoryStatusEx(&memory);
    return static_cast<SIZE_T>(static_cast<double>(memory.ullTotalPhys) * percent / 100);
}

} // namespace

void AgentCeiling::Open(const std::string& name, const AgentLimits& limits) {
    const std::scoped_lock lock(m_mutex);
    m_limits = limits;
    // Never closed, as the jobs. Memory that this process keeps for itself does the same for one window.
    const std::wstring person = L"Local\\NextEditor-person-" + std::wstring(name.begin(), name.end());
    if (const HANDLE memory = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Person), name.empty() ? nullptr : person.c_str()))
        if (void* const seen = MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Person))) m_person = static_cast<Person*>(seen);
    if (m_person == &m_lonely) WriteLog("warning", "Agent", std::format("This window decides alone when the person is there (error {})", GetLastError()));
    if (!m_person->isSet.exchange(1)) m_person->away = limits.away;
    m_own = CreateJobObjectW(nullptr, nullptr);
    Put(m_own, Last(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE, false));
    const std::wstring shared = L"Local\\NextEditor-agents-" + std::wstring(name.begin(), name.end());
    m_shared = CreateJobObjectW(nullptr, name.empty() ? nullptr : shared.c_str());
    const bool isThere = GetLastError() == ERROR_ALREADY_EXISTS;
    m_isAlone = !m_shared;
    if (!isThere) Cap(), Fence();
    else PutProcessors(), Look(0);
    m_follows = std::jthread([this](const std::stop_token& ends) { FollowPerson(ends); });
}

void AgentCeiling::Update(const AgentLimits& limits) {
    if (!m_own) return;
    const std::scoped_lock lock(m_mutex);
    const AgentLimits before = std::exchange(m_limits, limits);
    if (limits.processor != before.processor) Cap();
    if (limits.memory != before.memory || limits.programs != before.programs) Fence();
    if (limits.away != before.away) m_person->away = limits.away;
    if (limits.away != before.away || limits.processor != before.processor) PutProcessors();
    if (GetTickCount64() - m_measuredAt >= kMeasureEvery) Measure();
}

void AgentCeiling::FollowPerson(const std::stop_token& ends) {
    std::unique_lock lock(m_mutex);
    while (!m_ends.wait_for(lock, ends, kFollowEvery, [&] { return ends.stop_requested(); })) PutProcessors();
}

uint64_t AgentCeiling::Processors() {
    // From the job and not from the settings of this window, so that all the windows and keepers come to the same answer.
    const double limit = ChosenOf(Limited());
    const bool hasHalf = limit > 0 && limit <= kHalfOfComputer;
    double away = m_person->away;
    const double counts = hasHalf ? std::abs(away) : -std::abs(away);
    if (away != counts) m_person->away.compare_exchange_strong(away, counts);
    const double rested = m_person->isGiven ? m_person->rested.load() : SecondsOfRest();
    return AllBut(hasHalf && rested >= counts * 60 ? LeftForThePerson(Cores()) : FreeForThePerson(Cores(), limit));
}

void AgentCeiling::PutProcessors() {
    const uint64_t processors = Processors();
    if (!processors || m_refusesProcessors) return;
    Limits limits = LimitsOf(Limited());
    JOBOBJECT_BASIC_LIMIT_INFORMATION& basic = limits.BasicLimitInformation;
    if (!(basic.LimitFlags & JOB_OBJECT_LIMIT_AFFINITY)) return Fence(); // it lost the rest too
    const bool isNew = std::exchange(m_processors, processors) != processors;
    if (basic.Affinity == processors) return;
    // An editor of before puts all but the first cores there again and again. The limit holds them then too, so this one does not fight.
    if (!isNew && m_person->away <= 0 && basic.Affinity == AllBut(LeftForThePerson(Cores()))) return;
    basic.Affinity = processors;
    if (!Put(Limited(), limits)) WriteLog("warning", "Agent", std::format("Windows did not change the processors of the agents (error {})", GetLastError()));
}

void AgentCeiling::Cap() {
    const double all = m_limits.processor > 0 ? m_limits.processor : 100;
    PutLimit(Limited(), m_isSlow ? all / kSlower : m_limits.processor);
}

void AgentCeiling::Slow(bool isSlow, bool acts) {
    const std::scoped_lock lock(m_mutex);
    if (!m_own || std::exchange(m_isSlow, isSlow) == isSlow) return;
    const auto put = [&](HANDLE job) {
        Limits limits = LimitsOf(job);
        limits.BasicLimitInformation.PriorityClass = Last(0, isSlow).BasicLimitInformation.PriorityClass;
        if (!Put(job, limits)) WriteLog("warning", "Agent", std::format("Windows did not change the priority of the programs of the agents (error {})", GetLastError()));
    };
    put(m_own);
    if (m_isAlone) return Cap();
    if (!acts) return;
    put(m_shared);
    // From what is there, because the last change of any window counts, and not what this one has in its settings.
    const double now = LimitOf(m_shared), all = now > 0 ? now : 100, next = isSlow ? all / kSlower : all * kSlower;
    PutLimit(m_shared, next < 100 ? next : 0);
}

void AgentCeiling::Fence() {
    Limits limits = Last(m_isAlone ? JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE : 0, m_isSlow);
    JOBOBJECT_BASIC_LIMIT_INFORMATION& basic = limits.BasicLimitInformation;
    if (m_limits.programs > 0) basic.LimitFlags |= JOB_OBJECT_LIMIT_ACTIVE_PROCESS, basic.ActiveProcessLimit = static_cast<DWORD>(m_limits.programs);
    if (m_limits.memory > 0) basic.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY, limits.JobMemoryLimit = BytesOf(m_limits.memory);
    const DWORD withoutProcessors = basic.LimitFlags;
    if (const uint64_t processors = Processors(); processors && !m_refusesProcessors) basic.LimitFlags |= JOB_OBJECT_LIMIT_AFFINITY, basic.Affinity = processors;
    if (Put(Limited(), limits)) return;
    WriteLog("warning", "Agent", std::format("Windows did not take all the limits for the programs of the agents (error {})", GetLastError()));
    // Without the processors, so that the rest counts.
    m_refusesProcessors = true, basic.LimitFlags = withoutProcessors, basic.Affinity = 0;
    Put(Limited(), limits);
}

void AgentCeiling::Hold(void* process) {
    if (!m_own) return EndWithEditor(process);
    const std::scoped_lock lock(m_mutex);
    // The shared job comes first, because the one of this window has to be inside of it, and not the other way around.
    if (!m_isAlone && !AssignProcessToJobObject(m_shared, process)) {
        const DWORD error = GetLastError();
        if (error == ERROR_NOT_ENOUGH_QUOTA) {
            // The documentation says that Windows ends it, and it does not (measured on Windows 11 26300): it would run without a limit.
            TerminateProcess(process, kNoRoomForAgent);
            return WriteLog("error", "Agent", std::format("Claude Code did not start, because the agents of all the windows have {:g} programs open, which is the limit", m_limits.programs));
        }
        WriteLog("warning", "Agent", std::format("The agents of this window have limits of their own, because Windows refused the shared ones (error {})", error));
        m_isAlone = true;
        Cap(), Fence();
    }
    if (AssignProcessToJobObject(m_own, process)) return;
    WriteLog("warning", "Agent", std::format("A program of an agent runs without a limit (error {})", GetLastError()));
    EndWithEditor(process);
}

void AgentCeiling::Look(unsigned long programs) {
    const Limits now = LimitsOf(Limited());
    const JOBOBJECT_BASIC_LIMIT_INFORMATION& basic = now.BasicLimitInformation;
    const bool isFull = basic.LimitFlags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS && programs >= basic.ActiveProcessLimit;
    if (isFull && !std::exchange(m_isFull, isFull)) WriteLog("warning", "Agent", std::format("The agents have {} programs open, which is the limit, and no other one can start", programs));
    const bool isOut = basic.LimitFlags & JOB_OBJECT_LIMIT_JOB_MEMORY && static_cast<double>(now.PeakJobMemoryUsed) >= static_cast<double>(now.JobMemoryLimit) * kOfTheLimit;
    if (isOut && !std::exchange(m_isOutOfMemory, isOut)) WriteLog("warning", "Agent", std::format("The programs of the agents reached the limit of {:.1f} GB of memory, and Windows gives them no more", static_cast<double>(now.JobMemoryLimit) / 1e9));
    m_isFull = isFull;
}

void AgentCeiling::Measure() {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION now{};
    const HANDLE job = Limited();
    if (!QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &now, sizeof now, nullptr)) return;
    const ULONGLONG at = GetTickCount64();
    const long long used = now.TotalUserTime.QuadPart + now.TotalKernelTime.QuadPart;
    const double seconds = static_cast<double>(at - m_measuredAt) / 1e3, worked = static_cast<double>(used - m_used) / 1e7;
    const bool isFirst = !m_measuredAt;
    const DWORD all = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    m_measuredAt = at, m_used = used;
    m_text.clear();
    Look(now.ActiveProcesses);
    if (isFirst || !now.ActiveProcesses) return;
    const double percent = worked / seconds / all * 100;
    const JOBOBJECT_BASIC_LIMIT_INFORMATION basic = LimitsOf(job).BasicLimitInformation;
    const double limit = MostInReach(LimitOf(job), basic.LimitFlags & JOB_OBJECT_LIMIT_AFFINITY ? basic.Affinity : 0, static_cast<int>(all));
    const bool isHeld = limit > 0 && percent >= limit * kOfTheLimit;
    m_text = m_isSlow ? std::format("CPU {:.0f}% (slowed down)", percent) : isHeld ? std::format("CPU {:.0f}% (limit)", limit) : std::format("CPU {:.0f}%", percent);
}

AgentCeiling& GetAgentCeiling() {
    static AgentCeiling ceiling;
    return ceiling;
}

} // namespace next
