#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/processors.h"
#include "platform/procfs_linux.h"
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <format>
#include <map>
#include <mutex>
#include <sched.h>
#include <set>
#include <sys/resource.h>
#include <unistd.h>

namespace next {
namespace {

constexpr long long kMeasureEvery = 2000; // milliseconds
/// How far behind the usual programs those of the agents come.
constexpr int kNice = 10;

/// The time of processor of a program and of the children that it waited for, and who waits for it.
struct Used {
    double worked = 0;
    pid_t parent = 0;
};

/// What this window holds. It stays until the editor ends.
struct Held {
    /// Those that Hold took.
    std::set<pid_t> roots;
    /// Those and all that they started, at the last measure.
    std::map<pid_t, Used> seen;
    /// Hold comes from the thread that starts an agent.
    std::mutex mutex;
    bool isToldOfLimits = false;
};

long long Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/// The processors for the agents, among those that the editor may use. None when all of them are.
bool ForTheAgents(cpu_set_t& allowed) {
    static const uint64_t left = LeftForThePerson(CoresOfComputer());
    if (!left || sched_getaffinity(0, sizeof allowed, &allowed) != 0) return false;
    for (int each = 0; each < 64; ++each)
        if (left & (1ull << each)) CPU_CLR(each, &allowed);
    return CPU_COUNT(&allowed) > 0;
}

/// Says once that nothing stops the programs at a limit.
void TellAboutLimits(Held& held, const AgentLimits& limits) {
    if (held.isToldOfLimits || (limits.processor <= 0 && limits.memory <= 0 && limits.programs <= 0)) return;
    held.isToldOfLimits = true;
    WriteLog("warning", "Agent", "The limits of processor, memory and programs for the agents do not exist on Linux yet. Their programs have a lower priority and leave processors free");
}

} // namespace

void AgentCeiling::Open(const std::string&, const AgentLimits& limits) {
    m_limits = limits;
    if (!m_own) m_own = new Held;
}

void AgentCeiling::Update(const AgentLimits& limits) {
    if (!m_own) return;
    auto& held = *static_cast<Held*>(m_own);
    if (limits.processor != m_limits.processor || limits.memory != m_limits.memory || limits.programs != m_limits.programs) {
        m_limits = limits;
        const std::scoped_lock lock(held.mutex);
        TellAboutLimits(held, limits);
    }
    if (static_cast<unsigned long long>(Now()) - m_measuredAt >= kMeasureEvery) Measure();
}

void AgentCeiling::Hold(void* process) {
    if (!m_own) return; // every child ends with the editor anyway
    auto& held = *static_cast<Held*>(m_own);
    const auto child = static_cast<pid_t>(reinterpret_cast<intptr_t>(process));
    const std::scoped_lock lock(held.mutex);
    held.roots.insert(child);
    TellAboutLimits(held, m_limits);
    // Set before the program runs, so all that it starts has them too.
    if (getpriority(PRIO_PROCESS, static_cast<id_t>(child)) < kNice && setpriority(PRIO_PROCESS, static_cast<id_t>(child), kNice) != 0)
        WriteLog("warning", "Agent", "A program of an agent runs with the usual priority");
    // With sched_autogroup of Linux the priority counts only inside of a session, and this is the one of the whole session.
    if (FILE* const group = std::fopen(std::format("/proc/{}/autogroup", child).c_str(), "w")) {
        std::fprintf(group, "%d", kNice);
        std::fclose(group);
    }
    cpu_set_t allowed;
    if (ForTheAgents(allowed) && sched_setaffinity(child, sizeof allowed, &allowed) != 0) WriteLog("warning", "Agent", "A program of an agent may run on every processor");
}

/// Only the guard asks for it, and there is none on Linux yet.
void AgentCeiling::Slow(bool, bool) {}

void AgentCeiling::Measure() {
    auto& held = *static_cast<Held*>(m_own);
    const long long at = Now();
    const double seconds = static_cast<double>(at - static_cast<long long>(m_measuredAt)) / 1e3;
    const bool isFirst = !m_measuredAt;
    m_measuredAt = static_cast<unsigned long long>(at);
    m_text.clear();
    const std::scoped_lock lock(held.mutex);
    if (held.roots.empty() && held.seen.empty()) return;

    std::map<pid_t, ProcessStat> all;
    for (const pid_t process : AllProcesses())
        if (ProcessStat stat; ReadStat(std::filesystem::path("/proc") / std::to_string(process), stat) && stat.state != 'Z') all.emplace(process, std::move(stat));
    // Held, seen before, or started by one of those. One whose parent ended stays, as in a job of Windows.
    std::map<pid_t, Used> now;
    const auto take = [&](pid_t process, const ProcessStat& stat) { now.emplace(process, Used{stat.worked + stat.workedByChildren, stat.parent}); };
    for (const auto& [process, stat] : all)
        if (held.roots.contains(process) || held.seen.contains(process)) take(process, stat);
    for (bool isMore = true; isMore;) {
        isMore = false;
        for (const auto& [process, stat] : all)
            if (!now.contains(process) && now.contains(stat.parent)) take(process, stat), isMore = true;
    }
    std::erase_if(held.roots, [&](pid_t root) { return !all.contains(root); });
    double worked = 0;
    for (const auto& [process, used] : now) worked += used.worked;
    // The time of a child that ended moves to its parent, so what it had before is taken away. Unless nobody of these waited for it.
    for (const auto& [process, used] : held.seen)
        if (now.contains(process) || now.contains(used.parent)) worked -= used.worked;
    held.seen = std::move(now);
    if (isFirst || held.seen.empty()) return;
    const double percent = std::max(0.0, worked) / seconds / static_cast<double>(sysconf(_SC_NPROCESSORS_ONLN)) * 100;
    m_text = std::format("CPU {:.0f}%", std::min(percent, 100.0));
}

AgentCeiling& GetAgentCeiling() {
    static AgentCeiling ceiling;
    return ceiling;
}

} // namespace next
