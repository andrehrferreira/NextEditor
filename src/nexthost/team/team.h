#pragma once
#include "nexthost/lend/borrower.h"
#include "nexthost/lend/lender.h"
#include "nexthost/machines/serve.h"
#include "nexthost/part.h"
#include "nexthost/team/link.h"
#include "nexthost/team/meeting.h"
#include "nexthost/team/members.h"
#include "nexthost/team/store.h"
#include <memory>
#include <optional>

namespace next::team {

/// The network of a team: this computer and those of the people that an owner let in. Without one nothing runs: no program, no
/// port and no thread. See docs/specs/team-network.md.
class Team : public HostPart {
public:
    std::vector<HostOperation> Operations() override;
    void Open(HostBase& host) override;
    void Update(HostBase& host) override;
    bool IsNeeded() const override { return m_isOn && m_state == State::Member && (m_stays || m_lender.IsNeeded() || m_borrower.IsNeeded() || m_serving.IsNeeded()); }
    void Describe(Json& status) const override;
    void Close(HostBase& host) override;

private:
    enum class State { None, Making, Entering, Knocking, Member };

    /// What the door was asked for, one at a time. The operation waits for its end.
    struct Order {
        /// The word of `busy`: "make", "enter", "new-code", "no-code", "answer", "remove", "second" or "take-over".
        std::string what;
        bool isDone = false;
        /// Why it was not done, as a sentence.
        std::string problem = {};
    };

    // team_operations.cpp
    /// An operation that the person pressed for. `check` throws what stands in its way, before the press and after it. `begin` does
    /// it, and may open an order, for whose end the operation waits.
    HostOperation Pressed(const char* name, const char* help, const char* parameters, std::vector<std::string> required, std::function<void(const HostCall&)> check, std::function<Json(HostBase&, const HostCall&)> begin);
    /// What stands in the way of an order to the door.
    void CheckOrder() const;
    /// The same for an order that only an owner gives, and when `isForSecond` a second owner too.
    void CheckOwner(bool isForSecond) const;
    /// Who the call names, when this person is over them.
    const Members::Person& PersonOf(const HostCall& call) const;
    /// The one PC that the call names, or all those of its person.
    std::vector<std::string> PcsToRemove(const HostCall& call) const;
    void OpenOrder(const char* what) { m_order = std::make_shared<Order>(what); }
    void Make(HostBase& host, const HostCall& call);
    void Enter(HostBase& host, const HostCall& call);
    /// The code for the page, sealed for a window of this user.
    Json SealedCode() const;
    /// Opens the order `what` and says it.
    Json Ask(const char* what, const Json& order);
    Json Answer(const HostCall& call);
    Json Remove(const HostCall& call);
    Json MakeSecond(const HostCall& call);

    // team_projects.cpp
    std::vector<HostOperation> ProjectOperations();
    Json ShareProject(const HostCall& call);

    // team_lending.cpp
    std::vector<HostOperation> LendOperations();

    // team_serving.cpp
    std::vector<HostOperation> ServeOperations();

    // team_lines.cpp
    /// `open`, and what this computer has to say after it by itself.
    void OpenLink(HostBase& host);
    /// The list of the disk. The program answers with `members`.
    void SayList();
    void TakeLine(HostBase& host, const Json& line);
    void TakeMembers(HostBase& host, const Json& line);
    void TakeFailure(HostBase& host, const Json& line);
    /// What the program says of one other PC, which is in the list. True when its first address came.
    bool TakeWay(const std::string& kind, const std::string& pc, const Json& line);
    /// What another PC says. It can be anything.
    void TakeWord(HostBase& host, const std::string& pc, const Json& word);
    void SayTo(const std::string& pc, Json word);
    /// The changes that this PC does not have yet.
    void SendChanges(const std::string& pc, Members::Way& way);
    /// One PC after the other, and the end of the order after the last one.
    void RemoveNext();

    // team_code.cpp
    bool HasCode() const { return !m_store.secrets.letters.text.empty(); }
    /// The code of this network from now on. `by` is the PC that made it.
    void TakeCode(HostBase& host, std::string letters, int64_t time, const std::string& by);
    /// What another PC says of a code. It can be anything.
    void TakeCodeOf(HostBase& host, const std::string& pc, const Json& word);
    void ForgetCode(HostBase& host);
    /// A code that is too old, or that the door stopped because somebody was taken out.
    void LookAtCode(HostBase& host, const Json& changes = Json::array());
    /// Gives the code that was made here to this PC, when it is one of an owner.
    void SayCode(const std::string& pc);
    void SayCodeStopped();
    /// Asks who knocks with the code. The program says it again when they are others.
    void SayKnocks();
    void TakeKnocks(const Json& line);

    // team.cpp
    void TurnOn(HostBase& host);
    void TurnOff();
    /// Starts the program for a network that is begun now. Without the program nothing stays.
    void Begin(HostBase& host, State state, Kept kept);
    /// Nothing runs any more, and the files stay. Who waits for an order reads `problem`.
    void Rest(std::string problem);
    /// This computer is in no network from now on, and has no key of it any more.
    void Leave(Note note, std::string problem);
    /// Ends the making or the entering, with the reason in the page and for who waits.
    void GiveUp(const std::string& why, const std::string& sentence);
    void TakeFall();
    void EndOrder(std::string problem = {});
    /// Those that are connected were seen now.
    void NoteSeen();
    /// Writes what Windows did not let it write, and what may wait for a minute.
    void Keep(HostBase& host);
    void KeepNow(HostBase& host);
    /// What the page shows, without its number. Names are only here, and the letters of a code nowhere.
    Json Board() const;
    const char* StateName() const;
    const char* LinkName() const;

    State m_state = State::None;
    bool m_isOn = false, m_stays = false;
    Store m_store;
    Link m_link;
    Members m_members;
    Meeting m_meeting{m_link, m_store, m_members};
    lend::Lender m_lender{m_link, m_store, m_members};
    lend::TeamBorrower m_borrower{m_link, m_store, m_members};
    machines::Server m_serving{m_link, m_store, m_members};
    std::shared_ptr<Order> m_order;
    /// The order `make` without its password, for the same one again after a server that did not answer.
    Json m_make;
    /// The PCs that the order `remove` still has to take out.
    std::vector<std::string> m_toRemove;
    /// As the board has them.
    Json m_knocks = Json::array();
    size_t m_otherKnocks = 0;
    /// Who took this computer out, when the list said so. The line `taken-out` does not.
    std::string m_takenBy;
    /// The id of this computer, when the program said it.
    std::string m_me;
    std::optional<bool> m_door;
    /// A sentence for the page, until the next press.
    std::string m_problem;
    /// The list of the disk was said to the program, and its answer did not come yet.
    bool m_waitsForList = false;
    /// The key does not open. It can be another program that holds the file, so it is looked at again.
    bool m_isBroken = false;
    double m_looksAgainAt = 0;
    /// What may wait on its way to the disk, and when something was written the last time.
    bool m_isUnkept = false;
    double m_keptAt = 0;
    std::string m_pc, m_build;
    Json m_board = Json::object();
    long long m_version = 0;
};

} // namespace next::team
