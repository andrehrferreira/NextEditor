#pragma once
#include "nexthost/lend/desk.h"
#include "nexthost/lend/uses.h"
#include "nexthost/part.h"
#include "nexthost/team/link.h"
#include "nexthost/team/members.h"
#include "nexthost/team/store.h"
#include <map>
#include <optional>
#include <set>

namespace next::lend {

/// The PC that lends its graphics card: takes what others of the team ask for, brings their pictures, makes it when nobody here needs the
/// card, and gives the files only to the PC that asked. See docs/specs/team-network.md, "Hardware of others".
class Lender {
public:
    Lender(team::Link& link, const team::Store& store, const team::Members& members) : m_link(link), m_store(store), m_members(members) {}

    /// While this PC is in a network.
    void Update(HostBase& host);
    /// While it is in none: no run for others stays.
    void HasNoNetwork();
    /// The network is off since the host began, and `place` is the folder of it, empty when there is none. A run of the host before ends.
    void RestAt(HostBase& host, const std::filesystem::path& place);
    /// Nothing for others is on the card, and no network can bring any.
    bool IsAtRest() const { return m_isAtRest; }
    /// The network is turned off, or this PC leaves it. What is on the card for others ends.
    void Rest();
    /// The connection program fell, so it has to hear all again.
    void HasFallen();

    void SetOn(const std::string& pc);
    void SetOff(const std::string& pc) { m_lends.erase(pc); }
    /// What another PC says. It can be anything.
    void TakeWord(const std::string& pc, const Json& word);
    /// These two are false when the line is not for lending.
    bool TakeHash(const std::string& path, const std::string& file);
    bool TakeFetched(const Json& line);

    // ─── What the person of this PC does and sees ───────────────────────

    // What these three give is what went wrong, empty when nothing did.
    std::string Lend(const std::string& person, const std::string& kind, Minutes limit);
    std::string SetOnlyAway(bool isOnlyAway);
    std::string Stop(const std::string& id);
    Json Board() const;
    Json History() const;
    /// Something for others is on the card, or has to go to them.
    bool IsNeeded() const;

private:
    void TakeDesk();
    LentRuns& MakerOf(const Uses::Open& open) const;
    void Read(HostBase& host, const std::filesystem::path& place);
    void Forget();
    /// Ends what belongs to people or PCs that are not in the team any more.
    void TakeOut();
    /// The next step of one request.
    void Step(const std::string& id);
    void Bring(const Uses::Open& open);
    void Start(const Uses::Open& open);
    void LookAtRun(const Uses::Open& open);
    void OfferFiles(const Uses::Open& open);
    /// It ended without files. It stays until the other PC knows why.
    void End(const std::string& id, const char* end, const std::string& why, std::optional<double> minutes = {});
    void EndWith(const std::string& id, double minutes, Json more);
    /// Nothing of it stays but its line.
    void Close(const std::string& id, const std::string& end);
    /// Nobody gets or gives its files any more.
    void Withdraw(const std::string& id);
    void Keep(const std::string& id, Json more);
    double MinutesOf(const Uses::Open& open) const;
    bool WaitsForAway() const { return m_uses.IsOnlyAway() && !m_isAway; }
    /// How many come on the card before this one, or before a new one. Of a service: that wait for the same service.
    size_t Before(const std::string& id) const;

    void TakeRequest(const std::string& pc, const Json& word);
    /// A PC that asks and never takes what it asked for does not fill this one.
    void DropOldest(const std::string& person);
    /// Tells each PC what changed for it.
    void Tell();
    Json StateOf(const Uses::Open& open) const;
    Json LentTo(const std::string& person, const std::vector<Lendable>& all) const;
    /// The services for the page: what can be lent, who has or used something of it, and what is there now.
    Json ServicesBoard() const;
    Json NowOf(Lent group) const;
    Json HistoryOf(Lent group) const;
    void SayTo(const std::string& pc, Json word) { m_link.Say({{"do", "send"}, {"to", pc}, {"line", std::move(word)}}); }
    bool IsOn(const std::string& pc) const;

    void KeepWanted() const;
    /// Takes away the pictures that no run needs any more.
    void Sweep();
    std::filesystem::path PicturesOf(long long number) const { return m_place / "lent" / std::to_string(number); }
    /// In a check: the host falls here.
    void Dies(const char* step) const;

    team::Link& m_link;
    const team::Store& m_store;
    const team::Members& m_members;
    /// Both or none of them.
    Maker* m_maker = nullptr;
    KeyMaker* m_keys = nullptr;
    Uses m_uses;
    /// The folder of the network. Empty while nothing was read.
    std::filesystem::path m_place;
    bool m_isAway = false, m_isAtRest = false;
    /// The connection program knows nothing of the files yet.
    bool m_isFresh = true;
    std::string m_problem, m_diesAt;
    long long m_last = 0;
    /// The pictures that are on their way, by where they are put together, with the id of the request. And those that were told to stop.
    std::map<std::string, std::string> m_fetches;
    std::set<std::string> m_stopping;
    /// When the pictures of a request are asked for again.
    std::map<std::string, double> m_again;
    /// The files of a run that ended, by the id of the request, until all have their hash.
    struct Hashed {
        LentRun::File file;
        std::string hash = {};
    };
    std::map<std::string, std::vector<Hashed>> m_hashes;
    std::set<std::string> m_offered;
    /// What was said last: of each request, and to each PC that is connected.
    std::map<std::string, Json> m_told, m_lends;
    /// When a PC may ask for its lines again.
    std::map<std::pair<std::string, Lent>, double> m_asksAgain;
    bool m_toSweep = true;
    double m_sweepsAt = 0;
};

} // namespace next::lend
