#pragma once
#include "nexthost/part.h"
#include "nexthost/team/link.h"
#include "nexthost/team/members.h"
#include "nexthost/team/store.h"
#include <map>

namespace next::machines {

/// Who asks for a run on the other PC. That PC says it itself, so it is as true as that PC is.
enum class By { Person, Agent };

/// What `Server::MayRun` answers.
enum class May {
    /// It has no mark. It gets no answer at all, because one would tell it that there is something here.
    Nothing,
    /// It has the mark, but not the one for its agents.
    NotAgents,
    /// Nothing new begins on this PC now.
    Paused,
    Run,
};

/// The PC that works for others of the same person: which of them may run commands here. A mark is made only by the person at this PC,
/// and the list of the team alone never gives one. See docs/specs/remote-machines.md.
class Server {
public:
    Server(team::Link& link, const team::Store& store, const team::Members& members) : m_link(link), m_store(store), m_members(members) {}

    /// While this PC is in a network, after the lines of the connection program were taken.
    void Update(HostBase& host);
    /// The network is turned off, or this PC leaves it. The file stays, until the folder of the network goes.
    void Rest();
    /// The connection program fell or this PC came on: what was said before did not reach it, or not for sure.
    void HasFallen();
    void SetOn(const std::string& pc);

    /// The line between "may" and "may not": nothing starts for another PC without `May::Run` of this one, asked right before the start.
    /// It looks at the list of the team as it is now. False for each PC while that list is not here yet.
    May MayRun(const std::string& pc, By by) const;
    /// Another PC has a mark, so this one has to be there for it.
    bool IsNeeded() const { return !m_kept.marks.empty(); }

    // ─── What the person of this PC does and sees ───────────────────────

    // What these two give is what went wrong, empty when nothing did. What takes a right away counts at once, also when it could not be written.
    std::string Mark(const std::string& pc, bool isOn, bool forAgents);
    std::string Pause(bool isPaused);
    /// The other PCs of this person. `myPc` is this one.
    Json Board(const std::string& myPc) const;

private:
    struct Marked {
        /// The id of the person of this PC when the mark was made, and the number of the change that let the other PC in. A PC that went to
        /// somebody else and came back has another number, so it has no mark any more.
        std::string person;
        uint32_t number = 0;
        bool forAgents = false;
    };
    struct Kept {
        bool isPaused = false;
        /// By the id of the PC, which is its key.
        std::map<std::string, Marked> marks;
    };

    /// The PC as the list has it now, when it is one of this person.
    const team::Members::Pc* MineOf(const std::string& pc) const;
    /// The mark of this PC when it counts now.
    const Marked* MarkOf(const std::string& pc) const;
    void Read(HostBase& host);
    /// Throws when the file is not as this class writes it.
    static Kept KeptFrom(const Json& json);
    std::string Write(const Kept& kept) const;
    /// A right counts only after it is on the disk.
    std::string Give(Kept kept);
    /// A right ends now. A file that cannot be written is tried again.
    std::string TakeAway(Kept kept);
    /// Ends the marks of PCs that are not of this person any more.
    void TakeOut();
    /// Tells each marked PC what it may, and one that had a mark that it has none.
    void Tell();
    bool IsOn(const std::string& pc) const;
    /// In a check: the host falls here.
    void Dies(const char* step) const;

    team::Link& m_link;
    const team::Store& m_store;
    const team::Members& m_members;
    /// The folder of the network. Empty while nothing was read.
    std::filesystem::path m_place;
    Kept m_kept;
    /// What ended is still on the disk, and when it is tried again.
    bool m_isUnwritten = false;
    double m_writesAt = 0;
    /// What was said last to each PC, null when it has to be said again.
    std::map<std::string, Json> m_told;
    std::string m_diesAt;
};

} // namespace next::machines
