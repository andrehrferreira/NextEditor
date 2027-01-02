#pragma once
#include "nexthost/lend/desk.h"
#include "nexthost/lend/their_services.h"
#include "nexthost/lend/uses.h"
#include "nexthost/part.h"
#include "nexthost/team/link.h"
#include "nexthost/team/members.h"
#include "nexthost/team/store.h"
#include <map>
#include <optional>
#include <set>

namespace next::lend {

/// The PC that asks others of the team for a run of their script, or for work of a service with a key. Of the script it chooses the one that
/// can begin soonest. It gives only the one that it asks the pictures, and brings the files. All is in asked.json before anything is said, so that nothing is made twice after a fall. See
/// docs/specs/team-network.md, "Hardware of others" and "AI services of others".
class TeamBorrower : public Borrower {
public:
    /// The type of the file with the work, beside those of the pictures.
    static constexpr const char* kWork = "work";

    TeamBorrower(team::Link& link, const team::Store& store, const team::Members& members) : m_link(link), m_store(store), m_members(members) {}
    ~TeamBorrower() override;
    TeamBorrower(const TeamBorrower&) = delete;
    TeamBorrower& operator=(const TeamBorrower&) = delete;

    /// From now on the part with the services finds it.
    void Open() { TheDesk().borrower = this; }
    /// While this PC is in a network.
    void Update(HostBase& host);
    /// While it is in none. `isLocked` when there is one whose key does not open now: what was asked for waits then.
    void HasNoNetwork(bool isLocked);
    /// The network is turned off, or this PC leaves it. Those that are on hear at once that nobody waits any more. What was made stays
    /// until it is in the project.
    void Rest();
    /// While it is turned off, also since before the host began.
    void IsTurnedOff(HostBase& host);
    /// The connection program fell, so it has to hear all again.
    void HasFallen();

    void SetOn(const std::string& pc);
    void SetOff(const std::string& pc);
    /// What another PC says. It can be anything.
    void TakeWord(const std::string& pc, const Json& word);
    /// These two are false when the line is not for what was asked.
    bool TakeHash(const std::string& path, const std::string& file);
    bool TakeFetched(const Json& line);
    /// A PC that is on does not know yet that it can forget something.
    bool IsNeeded() const;

    // ─── For the part with the services ─────────────────────────────────

    bool IsLent() const override;
    std::string WhyNotAsk(size_t pictures, size_t largestPicture) const override { return Choose(pictures, largestPicture).why; }
    std::string Ask(const std::string& name, const std::vector<Picture>& pictures, const std::string& words) override;
    Asked LookAt(const std::string& name) const override;
    void KeepAsked(std::set<std::string> wanted) override;
    Json Services() const override;
    std::string WhyNotAskKey(const std::string& pc, const std::string& kind, double most, size_t pictures, size_t largestPicture) const override;
    std::string AskKey(const std::string& name, const std::string& pc, const std::string& kind, double most, const std::vector<Picture>& pictures, const std::string& work) override;

    // ─── What the person of this PC does and sees ───────────────────────

    /// What others lend to this person.
    Json Others() const;
    /// What was asked for and did not end yet.
    Json AskedNow() const;
    /// Gives why it did not, empty when it did.
    std::string Cancel(const std::string& id);
    /// Asks that PC for what this person used of it, and throws when it cannot.
    void AskUses(const std::string& pc);
    /// Its `lines`, and those of its `services` when it lends one, when they came at this time of SteadySeconds or later.
    std::optional<Json> UsesSince(const std::string& pc, double time) const;

private:
    struct Request {
        enum class Stage {
            /// Its pictures get their ids, and nobody heard of it.
            Hashes,
            /// The other PC may know it.
            Asks,
            Fetches,
            Made,
            Failed,
        };
        /// The name that who asked gave it, and the one that the other PC knows.
        std::string name, id;
        std::string pc, pcName, words;
        /// As they are in the request. Without `file` while they have no id. Of a service the last one is the work, with the type kWork.
        Json pictures = Json::array();
        int64_t asked = 0;
        bool isHeard = false;
        Stage stage = Stage::Hashes;
        /// As the other PC said them, once they were looked at.
        Json files = Json::array();
        std::string why = {};
        /// As in Uses. The ones below are of a service.
        std::string kind = kScript;
        uint64_t most = 0;
        std::string model = {};
        bool isNotMade = false;

        // Not on the disk, because the other PC and the connection program say it again.
        Json told = {};
        double saysAt = 0, fetchesAt = 0;
        bool isHashing = false, isOffered = false, isAnswered = false;

        bool HasEnded() const { return stage == Stage::Made || stage == Stage::Failed; }
        /// For the connection program that runs since now.
        void Restart() { told = {}, saysAt = fetchesAt = 0, isHashing = isOffered = isAnswered = false; }
    };
    /// A request that the other PC may forget, until it says that it did.
    struct Over {
        std::string id, pc;
        int64_t time = 0;
        double saysAt = 0;
    };
    /// What another PC said that it lends. It is kept for the next start too, but counts only once it was said on this connection.
    struct Lent {
        Json thing;
        bool isSaid = false;
    };
    struct Choice {
        std::string pc;
        /// Empty when there is one.
        std::string why;
    };

    /// What is on the disk of the network that this PC is in, when that was not read yet.
    void ReadOnce();
    void Read(const std::filesystem::path& place);
    bool IsInNetwork() const { return !m_place.empty() && !m_isAtRest; }
    void Forget();
    /// Writes all of it. While it cannot be written nothing new is said.
    bool Write();
    Choice Choose(size_t pictures, size_t largestPicture) const;
    /// Why this PC can not make it now, and how near it is to it. Empty when it can.
    std::string WhyNotOn(const std::string& pc, const Json& thing, size_t pictures) const;

    void Step(Request& request);
    bool IsAllHere(const Request& request) const;
    void Fetch(Request& request);
    /// All of its files are here, and the other PC may forget it.
    void TakeMade(Request& request);
    void Fail(Request& request, std::string why, bool isOver = false);
    /// Puts its files on the disk and then the request itself, before anybody hears of it. Gives why it could not.
    std::string Keep(Request request, const std::vector<Picture>& pictures);
    Json WordFor(const Request& request) const;
    /// What can have gone on for too long, or belongs to a PC that is not in the team any more.
    void GiveUpOld();
    /// Nobody gets or gives its files any more.
    void Withdraw(Request& request);
    void AddOver(const Request& request) { m_overs.push_back({.id = request.id, .pc = request.pc, .time = TimeNow()}); }
    void SayOver(Over& over);
    void TakeLent(const std::string& pc, const Json& word);
    void TakeUses(const std::string& pc, const Json& word);
    void TakeState(const std::string& pc, const Json& word);
    /// Why these files of another PC are not fetched, empty when they are good.
    std::string WhyNotFetch(const Request& request, const Json& files) const;
    /// The same for one file of a service.
    static std::string WhyNotOfKey(const Request& request, const Json& file);
    /// A text of another PC that goes to a person and a conversation: short, in one line, and it cannot end its own quotation.
    static std::string Said(const std::string& pc, const Json& why);
    std::string ProgressOf(const Request& request) const;

    static int64_t TimeNow();
    Request* Find(std::string_view id);
    bool IsOn(const std::string& pc) const;
    std::string NameOf(const std::string& pc) const;
    std::filesystem::path FolderOf(const Request& request) const { return m_place / "asked" / request.id; }
    std::filesystem::path FileOf(const Request& request, size_t number) const;
    /// One of its pictures, or the work of a service.
    std::filesystem::path PictureOf(const Request& request, size_t number) const;
    /// If this is a file of a request, also of one that is gone.
    bool IsHere(const std::filesystem::path& file) const { return !m_place.empty() && file.parent_path().parent_path() == m_place / "asked"; }
    void SayTo(const std::string& pc, Json word) { m_link.Say({{"do", "send"}, {"to", pc}, {"line", std::move(word)}}); }
    /// Takes away the folders that no request needs any more.
    void Sweep();
    /// In a check: the host falls here.
    void Dies(const char* step) const;

    team::Link& m_link;
    const team::Store& m_store;
    const team::Members& m_members;
    /// The folder of the network. Empty while nothing was read.
    std::filesystem::path m_place;
    std::vector<Request> m_open;
    std::vector<Over> m_overs;
    std::map<std::string, Lent> m_lends;
    TheirServices m_services;
    bool m_isLocked = false;
    /// The network is off, and only what was made is here.
    bool m_isAtRest = false;
    bool m_isUnwritten = false;
    double m_writesAt = 0;
    std::string m_problem, m_diesAt;
    std::optional<uint64_t> m_room;
    /// The files that are on their way, by where they are put together, with the id of the request. And those that were told to stop.
    std::map<std::string, std::string> m_fetches;
    std::set<std::string> m_stopping;
    /// The history of one PC, of the script and of its services apart. Only who lends a service is asked for those, because an older
    /// version does not answer that.
    struct Lines {
        struct Part {
            double cameAt = -1;
            Json lines = {};
        };
        double askedAt = 0;
        bool isOfServices = false;
        Part script = {}, services = {};

        bool CameSince(double time) const { return script.cameAt >= time && (!isOfServices || services.cameAt >= time); }
    };
    std::map<std::string, Lines> m_lines;
    bool m_toSweep = true;
    double m_sweepsAt = 0;
};

} // namespace next::lend
