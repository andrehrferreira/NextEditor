#include "nexthost/team/team.h"
#include "nexthost/places.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace next::team {
namespace {

const HostPartEntry kEntry("team", []() -> std::unique_ptr<HostPart> { return std::make_unique<Team>(); });

constexpr double kBetweenLooks = 5, kBetweenWrites = 60;

std::string NameOfComputer() {
#ifdef _WIN32
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    return GetComputerNameW(name, &size) ? PathText(name) : "PC";
#else
    char name[256] = {};
    return ::gethostname(name, sizeof(name) - 1) == 0 && name[0] != '\0' ? std::string(name) : "PC";
#endif
}

} // namespace

void Team::Open(HostBase& host) {
    m_pc = NameOfComputer(), m_build = nexthost::BuildOf(host.Editor());
    m_store.Open(host.Store("team"));
    m_version = Now() * 1000; // of another life of the host than any before
    m_borrower.Open();
    Update(host);
}

void Team::Update(HostBase& host) {
    m_stays = host.Setting("team.stays") != 0;
    if (const bool isOn = host.Setting("team.enabled") != 0; isOn != m_isOn) {
        m_isOn = isOn;
        if (isOn) TurnOn(host);
        else KeepNow(host), Rest("The network of the team was turned off");
    }
    if (m_isBroken && SteadySeconds() > m_looksAgainAt) TurnOn(host);
    bool hasFallen = false;
    for (const Json& line : m_link.Take(host, hasFallen)) {
        if (m_state == State::None) break; // a line before this one ended it
        try {
            TakeLine(host, line);
        } catch (const std::exception&) {
            host.Log(LogLevel::Warning, "team", "The connection program said a line that is not as it should be");
        }
    }
    if (hasFallen && m_state != State::None) TakeFall();
    LookAtCode(host);
    if (m_link.Update(host)) OpenLink(host);
    if (m_state != State::None) Keep(host);
    if (m_state == State::Member) m_meeting.Update(host, m_me), m_lender.Update(host), m_serving.Update(host);
    else if (m_isOn && m_state == State::None && !m_isBroken) m_lender.HasNoNetwork();
    else if (!m_isOn && !m_lender.IsAtRest()) m_lender.RestAt(host, m_store.Settled());
    if (m_state == State::Member) m_borrower.Update(host);
    else if (m_isOn) m_borrower.HasNoNetwork(m_isBroken);
    else m_borrower.IsTurnedOff(host);
    m_store.TryAgain();
    if (Json board = Board(); board != m_board) m_board = std::move(board), ++m_version;
}

void Team::Close(HostBase& host) {
    NoteSeen();
    KeepNow(host);
    m_meeting.Close();
    m_link.Stop(); // the object stays, so that the others hear of the end at once
}

// ─── The start and the end ──────────────────────────────────────────────────

void Team::TurnOn(HostBase& host) {
    m_isBroken = false, m_problem.clear();
    switch (m_store.Look()) {
    case Store::Found::Nothing: return;
    case Store::Found::CutOff: return m_store.SetNote({"cut-off", "", Now()});
    case Store::Found::Broken:
        m_isBroken = true, m_looksAgainAt = SteadySeconds() + kBetweenLooks;
        m_problem = "The key of this PC cannot be opened by your user of Windows. Leave the team and enter again";
        return;
    case Store::Found::Whole: break;
    }
    m_state = m_store.kept.stage == Stage::Member ? State::Member : State::Knocking;
    m_link.Start(host);
}

void Team::Begin(HostBase& host, State state, Kept kept) {
    if (m_isBroken) Leave({}, "");
    if (std::string problem = m_store.Begin(std::move(kept)); !problem.empty()) throw std::runtime_error(problem);
    m_store.SetNote({});
    m_state = state;
    m_link.Start(host);
    if (!m_link.Update(host)) {
        const std::string problem = m_link.Problem();
        Leave({}, problem);
        throw std::runtime_error(problem);
    }
    OpenLink(host);
}

void Team::Rest(std::string problem) {
    EndOrder(std::move(problem));
    m_lender.Rest(), m_borrower.Rest(), m_serving.Rest();
    m_meeting.Close();
    m_link.Stop();
    m_members.Clear(), m_me.clear(), m_make = Json(), m_door.reset(), m_problem.clear();
    m_knocks = Json::array(), m_otherKnocks = 0, m_takenBy.clear();
    m_waitsForList = m_isBroken = m_isUnkept = false;
    m_state = State::None;
}

void Team::Leave(Note note, std::string problem) {
    Rest("It was stopped");
    m_borrower.HasNoNetwork(false); // its folder goes
    m_store.Forget();
    m_store.SetNote(std::move(note));
    m_problem = std::move(problem);
}

void Team::GiveUp(const std::string& why, const std::string& sentence) {
    EndOrder(sentence);
    Leave(why.empty() ? Note() : Note{why, "", Now()}, sentence);
}

void Team::TakeFall() {
    constexpr const char* kFell = "The connection program fell. Look at the page, and press again if it was not done";
    // The password and the letters are not here any more, so these two cannot go on.
    if (m_state == State::Making) return GiveUp("not-made", kFell);
    if (m_state == State::Entering) return GiveUp("", kFell);
    EndOrder(kFell);
    NoteSeen();
    m_members.AllOff(), m_meeting.HasFallen(), m_lender.HasFallen(), m_borrower.HasFallen(), m_serving.HasFallen(), m_door.reset();
    m_knocks = Json::array(), m_otherKnocks = 0; // the next one says them again
    m_waitsForList = false;
}

void Team::EndOrder(std::string problem) {
    if (!m_order) return;
    m_order->isDone = true, m_order->problem = std::move(problem);
    m_order.reset();
    m_toRemove.clear();
}

// ─── The disk ───────────────────────────────────────────────────────────────

void Team::NoteSeen() {
    for (const auto& [pc, way] : m_members.Ways())
        if (way.IsOn()) m_store.kept.seen[pc] = Now(), m_isUnkept = true;
}

void Team::Keep(HostBase& host) {
    if (m_store.kept.stage == Stage::Member && !m_store.IsSettled()) m_store.Settle();
    if (m_isUnkept && SteadySeconds() - m_keptAt > kBetweenWrites) KeepNow(host);
}

void Team::KeepNow(HostBase& host) {
    if (m_state == State::None) return;
    m_isUnkept = false, m_keptAt = SteadySeconds();
    if (!m_store.WriteKept().empty()) host.Log(LogLevel::Warning, "team", "The file of the network could not be written");
}

// ─── What the page shows ────────────────────────────────────────────────────

void Team::Describe(Json& status) const { status["team"] = {{"state", StateName()}, {"link", LinkName()}, {"process", m_link.Process()}, {"on", m_members.CountOn()}}; }

const char* Team::StateName() const {
    if (!m_isOn) return "off";
    switch (m_state) {
    case State::Making: return "making";
    case State::Entering: return "entering";
    case State::Knocking: return "knocking";
    case State::Member: return "member";
    default: return "none";
    }
}

const char* Team::LinkName() const {
    switch (m_link.Now()) {
    case Link::State::Starting: return "starting";
    case Link::State::On: return "on";
    case Link::State::Stopped: return "stopped";
    default: return "none";
    }
}

Json Team::Board() const {
    const Kept& kept = m_store.kept;
    const Note& note = m_store.LastNote();
    const std::string role = m_members.Role();
    const bool isOwner = role == "owner", isSecond = role == "second";
    const bool mayAsk = m_state == State::Member && m_door == true && m_link.Now() == Link::State::On;
    Json board = {{"state", StateName()}, {"server", m_state == State::None ? "" : kept.server}, {"pc", m_pc}, {"link", LinkName()}, {"door", m_door ? Json(*m_door) : Json()}, {"problem", m_link.Problem().empty() ? m_problem : m_link.Problem()}, {"busy", m_order ? m_order->what : ""}, {"role", role}, {"waits", nullptr}, {"code", nullptr}, {"knocks", m_knocks}, {"otherKnocks", m_otherKnocks}, {"people", m_members.Board(m_me, kept.seen)}, {"wantsSecond", isOwner && m_members.WantsSecond()}, {"can", {{"code", mayAsk && (isOwner || isSecond)}, {"answer", mayAsk && (isOwner || isSecond)}, {"remove", mayAsk && (isOwner || isSecond)}, {"second", mayAsk && isOwner}, {"takeOver", mayAsk && isSecond}}}, {"note", nullptr}};
    if (m_state == State::Knocking) board["waits"] = {{"number", kept.number}, {"inviter", kept.inviter}, {"since", kept.since}};
    if (HasCode()) board["code"] = {{"until", m_store.secrets.codeTime + kCodeCounts}};
    if (!note.why.empty()) board["note"] = {{"why", note.why}, {"by", note.by}, {"time", note.time}};
    return board;
}

} // namespace next::team
