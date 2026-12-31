#pragma once
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// When the guard acts. 0 is not to look at that.
struct GuardLimits {
    bool isOn = true;
    /// Percent of the memory of the computer that has to stay free.
    double memory = 5;
    /// Seconds that a small new program may take to start and end.
    double start = 5;
    /// Seconds that a short sleep of the guard may end too late.
    double late = 1;
};

/// A program that runs, as the guard sees it.
struct GuardProgram {
    unsigned long id = 0;
    unsigned long parent = 0;
    /// When it started, in the units of Windows. Together with the id it is one program and never another.
    unsigned long long born = 0;
    std::string name;
    /// Memory that Windows promised to it, in bytes.
    double memory = 0;
    /// Seconds of processor that it used.
    double worked = 0;
    /// It is inside of the fence of the agents.
    bool isOfAgents = false;
};

/// What was measured at one moment.
struct GuardLook {
    /// Seconds, on a clock that stands still while the computer sleeps.
    double now = 0;
    /// Bytes: the memory of the computer, what of it is free, and what Windows can still promise.
    double memory = 0, free = 0, promise = 0;
    /// Seconds that the sleep before this look ended too late.
    double late = 0;
    /// Seconds that the last small program took, or the one that has not ended yet when it takes longer.
    double start = 0;
    /// Programs of the agents that run.
    int running = 0;
    /// All the programs, when GuardRules::NeedsPrograms asked for them.
    std::vector<GuardProgram> programs = {};
};

struct GuardStep {
    enum class Kind {
        None,
        /// The programs of the agents get less of the processor.
        SlowDown,
        /// They get all of it back.
        GiveBack,
        /// `program` has to end. GuardRules::Refuse says that it cannot.
        End,
        /// Nothing ends, because it is not from the agents, or because no program of theirs stands out. `program` is the one outside
        /// of the fence, without a name when there is none.
        Leave
    };
    Kind kind = Kind::None;
    GuardProgram program;
    /// What was too much, with its numbers. Such as "2.1 GB of 64 GB of memory were free, and 3.2 GB have to stay free".
    std::string reason;
    /// What `program` did, such as "it took 21.5 GB".
    std::string deed;
};

/// Decides what the guard does, from what was measured. It measures nothing and ends nothing, so a check can give it any numbers.
/// The steps, the limits and their reasons are in docs/specs/agent-ceiling.md.
class GuardRules {
public:
    /// `isSlow` when the agents were slowed down by a window that is gone now.
    explicit GuardRules(bool isSlow = false) : m_isSlow(isSlow) {}

    /// The next look has to have the programs. While all is well only one in 5 seconds has.
    bool NeedsPrograms() const;
    GuardStep Look(const GuardLook& look, const GuardLimits& limits);
    /// The program of the last step did not end, so the next look chooses another one.
    void Refuse(const GuardProgram& program);

private:
    /// Something that is too much, and since when.
    struct Trouble {
        double since = -1, last = -1;
        void Take(double now, bool isBad, double forgetsAfter);
        bool IsHeld(double now, double seconds) const { return since >= 0 && last == now && now - since >= seconds; }
    };
    struct Troubles {
        Trouble memory, late, start;
        bool Any() const { return memory.since >= 0 || late.since >= 0 || start.since >= 0; }
    };
    /// The programs of the last moment in which all was well. What grew since then is the cause.
    struct Before {
        double at = -1;
        std::vector<GuardProgram> programs;
    };

    GuardStep Choose(const GuardLook& look, bool isMemory, std::string reason);

    Troubles m_now;
    /// Those that chose the last program, which count on when it did not end.
    Troubles m_ofLast;
    Before m_before;
    double m_at = 0, m_troubledAt = -1;
    bool m_isSlow = false;
    /// Who started the last program that ended, and the one of before, which counts again when it did not end.
    GuardProgram m_starter, m_starterBefore;
    std::set<unsigned long> m_refused;
    /// Id and birth of what ended. Windows can take long to take it away, and until then it still shows its memory.
    std::set<std::pair<unsigned long, unsigned long long>> m_ended;
    /// Names of the programs outside of the fence that were told already.
    std::set<std::string> m_told;
};

/// The editor and Claude Code themselves, by the name of their program. They never end, also not one that an agent started.
bool IsNeverEnded(std::string_view name);
/// The program that an editor put into the fence, which is the Claude Code of a conversation, above this one. Without an id when who
/// started them is gone.
GuardProgram AgentOf(const std::vector<GuardProgram>& programs, const GuardProgram& program);

} // namespace next
