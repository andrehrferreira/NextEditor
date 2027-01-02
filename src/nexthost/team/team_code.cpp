#include "nexthost/team/team.h"
#include "nexthost/windows.h"
#include <algorithm>

/// The code that lets people in, and who knocks with it. Every owner has its letters, because without them a knock cannot be read.
namespace next::team {
namespace {

/// A clock that is further ahead than this is wrong.
constexpr int64_t kClocksDiffer = 24 * 60 * 60;

} // namespace

void Team::TakeCode(HostBase& host, std::string letters, int64_t time, const std::string& by) {
    Secrets& secrets = m_store.secrets;
    secrets.letters.text = std::move(letters), secrets.codeTime = time, secrets.codeBy = by;
    m_knocks = Json::array(), m_otherKnocks = 0; // those of the code before went with it
    if (!m_store.WriteSecrets().empty()) host.Log(LogLevel::Warning, "team", "The code could not be written");
    SayKnocks();
}

void Team::TakeCodeOf(HostBase& host, const std::string& pc, const Json& word) {
    const Members::Person* from = m_members.PersonOf(pc);
    if (!from || !from->IsAnyOwner() || !m_members.IsAnyOwner() || !word.contains("letters")) return;
    const Secrets& mine = m_store.secrets;
    const Json& letters = word["letters"];
    const Json time = word.value("time", Json());
    if (letters.is_null()) {
        // Another owner can stop it too, and then the time says which one. It can be late, and there is a newer one here.
        if (mine.codeBy == pc || (HasCode() && time == mine.codeTime)) ForgetCode(host);
        return;
    }
    if (!letters.is_string() || !IsLetters(letters.get_ref<const std::string&>()) || letters == mine.letters.text) return;
    const int64_t made = time.is_number_integer() && time >= 0 && time <= Now() + kClocksDiffer ? time.get<int64_t>() : Now();
    if (made + kCodeCounts > Now() && (!HasCode() || mine.codeBy == pc || made > mine.codeTime)) TakeCode(host, letters, made, pc);
}

void Team::ForgetCode(HostBase& host) {
    if (!HasCode()) return;
    Secrets& secrets = m_store.secrets;
    Wiped().text.swap(secrets.letters.text);
    secrets.codeTime = 0, secrets.codeBy.clear();
    m_knocks = Json::array(), m_otherKnocks = 0;
    if (!m_store.WriteSecrets().empty()) host.Log(LogLevel::Warning, "team", "The end of the code could not be written");
    m_link.Say({{"do", "knocks"}});
}

void Team::LookAtCode(HostBase& host, const Json& changes) {
    if (!HasCode() || m_members.People().empty()) return; // without the list nobody knows yet whose PC this is
    const int64_t made = m_store.secrets.codeTime;
    const bool isStopped = std::ranges::any_of(changes, [&](const Json& each) {
        const std::string what = each.value("change", "");
        return (what == "remove" || what == "takes-over") && each.value("time", made) >= made; // an old one can come late
    });
    if (isStopped || !m_members.IsAnyOwner() || Now() >= made + kCodeCounts) ForgetCode(host);
}

void Team::SayCode(const std::string& pc) {
    const Secrets& secrets = m_store.secrets;
    const Members::Person* person = m_members.PersonOf(pc);
    if (!HasCode() || secrets.codeBy != m_me || !person || !person->IsAnyOwner()) return;
    SayTo(pc, {{"say", "code"}, {"letters", secrets.letters.text}, {"time", secrets.codeTime}});
}

void Team::SayCodeStopped() {
    if (!HasCode()) return;
    for (const auto& [pc, way] : m_members.Ways())
        if (way.IsOn() && m_members.PersonOf(pc)->IsAnyOwner()) SayTo(pc, {{"say", "code"}, {"letters", nullptr}, {"time", m_store.secrets.codeTime}});
}

void Team::SayKnocks() {
    if (HasCode()) m_link.Say({{"do", "knocks"}}, "letters", m_store.secrets.letters.text);
}

void Team::TakeKnocks(const Json& line) {
    if (!HasCode()) return; // said before the code ended
    Json knocks = Json::array();
    for (const Json& each : line.at("knocks")) knocks.push_back({{"knock", each.at("knock")}, {"name", ShownName(each.at("name").get_ref<const std::string&>())}, {"pc", ShownName(each.at("pc").get_ref<const std::string&>())}, {"number", each.at("number")}, {"time", each.at("time")}});
    m_otherKnocks = line.at("others");
    m_knocks = std::move(knocks);
}

} // namespace next::team
