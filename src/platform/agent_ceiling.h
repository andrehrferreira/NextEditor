#pragma once
#include <atomic>
#include <mutex>
#include <string>

namespace next {

/// The most that the agents of all the windows may have together, with all that they start. 0 is no limit.
struct AgentLimits {
    /// Percent of all the processors of the computer.
    double processor = 0;
    /// Percent of the memory of the computer. A program that asks for more is told that there is none.
    double memory = 0;
    /// Programs that run at the same time. The next one does not start.
    double programs = 0;
};

/// Code with which Claude Code ends when the agents have as many programs open as they may.
inline constexpr unsigned long kNoRoomForAgent = 1816;

/// The fence around the programs of the agents, with all that they start: a build that an agent runs counts too, and the computer goes
/// on answering. It is one for all the windows that remember in the same folder, and not one for each. The programs also come after
/// the usual ones and never run on the first cores, so that what the person does goes first. None of them can leave it or choose the
/// processors of a program (docs/specs/agent-ceiling.md).
class AgentCeiling {
public:
    /// The windows with the same name share the ceiling, and an empty name is of this window alone. The first window that opens it
    /// gives it its limits. After that only a change does.
    void Open(const std::string& name, const AgentLimits& limits);
    /// Puts new limits to use at once, for all the windows. Also measures now and then. To call in every frame.
    void Update(const AgentLimits& limits);
    /// Takes a program that does not run yet. Windows ends it, and what it started, when this editor ends.
    void Hold(void* process);
    /// Gives them a quarter of what they have of the processor, and lets every other program go first, or gives it back. For the
    /// guard, from its thread. The window that decides it `acts` for all of them, and the others only follow.
    void Slow(bool isSlow, bool acts);
    /// What the agents of all the windows use now, such as "CPU 23%", "CPU 40% (limit)" or "CPU 8% (slowed down)". Empty while no program of them runs.
    const std::string& Text() const { return m_text; }

    /// The limits of now, for a keeper that holds the ceiling open.
    const AgentLimits& Given() const { return m_limits; }

    /// The jobs, for the recorder: that of all the windows, and that of this one, whose programs are in both. Null before Open.
    void* All() const { return Limited(); }
    void* Own() const { return m_own; }

private:
    void Measure();
    /// Says in the log, once, that a limit stops the programs, and puts back what a program or an editor of before took away.
    void Look(unsigned long programs);
    /// The job that has the ceiling: the one of all the windows, or that of this one when Windows refused the other.
    void* Limited() const { return m_isAlone ? m_own : m_shared; }
    /// Puts the memory, the number of programs and the processors on that job.
    void Fence();
    /// The same with the part of the processor.
    void Cap();

    /// Of what the thread of the guard changes too.
    std::mutex m_mutex;
    void* m_shared = nullptr;
    /// Those of this window, inside of the shared one. It ends them with the editor.
    void* m_own = nullptr;
    std::atomic<bool> m_isAlone = false;
    bool m_isSlow = false;
    AgentLimits m_limits;
    std::string m_text;
    unsigned long long m_measuredAt = 0; // milliseconds
    long long m_used = 0;                // time of processor, in units of 100 nanoseconds
    bool m_refusesProcessors = false;
    bool m_isFull = false;
    bool m_isOutOfMemory = false;
};

/// The ceiling of this editor.
AgentCeiling& GetAgentCeiling();

} // namespace next
