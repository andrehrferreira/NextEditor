#include "nexthost/team/team.h"
#include "nexthost/windows.h"
#include <algorithm>

/// What is said with the connection program, by the lines of link/README.md, and through it with the other PCs.
namespace next::team {
namespace {

constexpr size_t kMostChanges = 500;
constexpr const char* kThisComputer = "127.0.0.1:";

std::string DoorOf(const std::string& server) { return server.starts_with(kThisComputer) ? "http://" + server : "https://" + server + ":8443"; }

/// The word of `do` for one of `busy`, which a failure has in `what`.
std::string_view DoOf(std::string_view busy) {
    if (busy == "no-code") return "stop-code";
    return busy == "remove" || busy == "second" || busy == "take-over" ? "change" : busy;
}

} // namespace

void Team::OpenLink(HostBase& host) {
    const Kept& kept = m_store.kept;
    Json order = {{"do", "open"}, {"door", DoorOf(kept.server)}, {"listen", host.IsHidden() ? Json::array({"127.0.0.1"}) : Json::array({"0.0.0.0", "::"})}, {"port", kept.port}};
    if (!kept.network.empty()) order["network"] = kept.network;
    if (!kept.relay.empty()) order["relay"] = kept.relay;
    for (const auto& [pc, address] : kept.addresses) order["addresses"][pc] = Json::array({address});
    m_link.Say(order, "key", m_store.secrets.key.text);
    if (m_state == State::Knocking) m_link.Say({{"do", "wait"}, {"knock", kept.knock}});
}

void Team::SayList() {
    m_waitsForList = true;
    m_link.Say({{"do", "members"}, {"changes", m_store.Changes()}});
}

void Team::TakeLine(HostBase& host, const Json& line) {
    const std::string kind = line.at("is");
    Kept& kept = m_store.kept;
    if (kind == "is-open") {
        m_me = line.at("id");
        if (const int port = line.at("port"); port != kept.port) kept.port = port, m_isUnkept = true;
        m_link.SetOn();
        if (m_state == State::Member) SayList();
    } else if (kind == "members") {
        TakeMembers(host, line);
    } else if (kind == "made") {
        EndOrder();
    } else if (kind == "code") {
        TakeCode(host, line.at("letters"), Now(), m_me);
        for (const auto& [pc, way] : m_members.Ways())
            if (way.IsOn()) SayCode(pc);
        EndOrder();
    } else if (kind == "no-code") {
        SayCodeStopped();
        ForgetCode(host);
        EndOrder();
    } else if (kind == "knocks") {
        TakeKnocks(line);
    } else if (kind == "answered") {
        std::erase_if(m_knocks.get_ref<Json::array_t&>(), [&](const Json& each) { return each.at("knock") == line.at("knock"); });
        EndOrder();
    } else if (kind == "changed") {
        RemoveNext();
    } else if (kind == "taken-out") {
        Leave({"taken-out", m_takenBy, Now()}, "");
    } else if (kind == "knocked" && m_state == State::Entering) {
        const std::string network = line.at("network");
        if (!IsId(network)) return GiveUp("", Sentence("bad-invitation"));
        kept.network = network, kept.relay = line.at("relay"), kept.knock = line.at("knock"), kept.number = line.at("number");
        kept.inviter = ShownName(line.at("name").get_ref<const std::string&>()), kept.since = Now();
        kept.stage = Stage::Knocking, m_state = State::Knocking;
        KeepNow(host);
        EndOrder();
    } else if (kind == "not-let-in" && m_state == State::Knocking) {
        Leave({line.at("why") == "no" ? "no" : "gone", kept.inviter, Now()}, "");
    } else if (kind == "door") {
        m_door = line.at("on").get<bool>();
    } else if (kind == "is-on" || kind == "way" || kind == "is-off") {
        if (TakeWay(kind, line.at("id"), line)) KeepNow(host);
    } else if (kind == "came") {
        TakeWord(host, line.at("id"), line.at("line"));
    } else if (kind == "signed-records" || kind == "checked-records") {
        m_meeting.TakeBatch(line);
    } else if (kind == "hashed") {
        if (!m_lender.TakeHash(line.at("path"), line.at("file")) && !m_borrower.TakeHash(line.at("path"), line.at("file"))) m_meeting.TakeHash(line.at("path"), line.at("file"));
    } else if (kind == "failed" && line.value("what", "") == "hash") {
        if (!m_lender.TakeHash(line.at("path"), "") && !m_borrower.TakeHash(line.at("path"), "")) m_meeting.TakeHash(line.at("path"), ""); // another program holds it, or it is gone again: nothing for the log
    } else if (kind == "whole" || kind == "piece-count" || (kind == "failed" && line.value("what", "") == "fetch")) {
        if (!m_lender.TakeFetched(line) && !m_borrower.TakeFetched(line)) m_meeting.TakeFetched(line);
    } else if (kind == "failed" || kind == "bad-command") {
        TakeFailure(host, line);
    }
}

void Team::TakeMembers(HostBase& host, const Json& line) {
    Kept& kept = m_store.kept;
    const auto changes = line.find("changes");
    const bool hasNews = changes != line.end() && !changes->empty();
    // On the disk before anybody hears of them.
    if (hasNews && !m_store.AddChanges(*changes).empty()) host.Log(LogLevel::Warning, "team", "The list of the team could not be written");
    for (const Json& change : hasNews ? *changes : Json::array()) {
        // Looked up before the list changes, because after takes-over the one before is not in it.
        const std::string what = change.value("change", "");
        const bool isMe = what == "remove" ? change.value("key", "") == m_me : what == "takes-over" && m_members.Role() == "owner";
        const Members::Person* by = isMe ? m_members.PersonOf(change.value("by", "")) : nullptr;
        if (isMe) m_takenBy = by ? by->name : "";
    }
    const bool wasOwner = m_members.IsAnyOwner();
    m_members.Take(line);
    const bool isFirst = std::exchange(m_waitsForList, false);
    const auto hasLeft = [&](const auto& each) { return !m_members.PersonOf(each.first); };
    std::erase_if(kept.addresses, hasLeft), std::erase_if(kept.seen, hasLeft);
    if (m_state != State::Member && m_members.Me()) {
        const std::string network = line.at("network");
        if (!IsId(network) || (!kept.network.empty() && network != kept.network)) return;
        kept.network = network, kept.stage = Stage::Member, m_state = State::Member;
        kept.knock.clear(), kept.number.clear(), kept.inviter.clear(), kept.since = 0;
        KeepNow(host);
        m_store.Settle();
    }
    LookAtCode(host, hasNews ? *changes : Json::array());
    if (isFirst) SayKnocks();
    if (!hasNews) return;
    m_meeting.ListChanged();
    for (const auto& [pc, way] : m_members.Ways()) {
        if (!way.IsOn()) continue;
        SendChanges(pc, *m_members.WayOf(pc));
        SayCode(pc); // it can be one of an owner only now
        if (!wasOwner && m_members.IsAnyOwner()) SayTo(pc, {{"say", "asks-code"}}); // what was said before did not count yet
    }
}

void Team::TakeFailure(HostBase& host, const Json& line) {
    const std::string what = line.value("what", ""), why = line.value("why", ""), sentence = Sentence(why);
    if (what == "call") {
        Members::Way* way = m_members.WayOf(line.at("id"));
        if (way && !way->IsOn()) *way = {.way = "off", .why = why == "other-version" ? why : ""};
        return;
    }
    host.Log(LogLevel::Warning, "team", "The connection program did not do " + (what.empty() ? "an order" : what) + ". " + sentence);
    if (m_state == State::Making) {
        if (what == "make" && why == "door-is-off") return m_door = false, EndOrder(sentence); // the same order may come again
        return GiveUp("not-made", sentence);
    }
    if (m_state == State::Entering) return GiveUp(why == "no-such-code" ? "gone" : "", sentence);
    if (what == "open") return EndOrder(sentence), m_link.GiveUp("The network could not start. " + sentence);
    if (what == "members" && m_waitsForList && !m_store.Changes().empty()) return m_store.DropChanges(), SayList(); // the door has the whole list
    if (what == "knocks" && why == "no-such-code") return ForgetCode(host); // another owner stopped it while this PC was off
    if (m_order && DoOf(m_order->what) == what) EndOrder(sentence);
}

// ─── The other PCs ──────────────────────────────────────────────────────────

bool Team::TakeWay(const std::string& kind, const std::string& pc, const Json& line) {
    Members::Way* way = m_members.WayOf(pc);
    if (!way) return false;
    m_isUnkept = true;
    if (kind == "is-off") {
        m_meeting.SetOff(pc), m_lender.SetOff(pc), m_borrower.SetOff(pc);
        // Both called at once, and the other one of the two connections stays.
        if (line.value("why", "") == "called-twice") return *way = {.way = "calling"}, false;
        *way = {.way = "off"};
        m_store.kept.seen[pc] = Now();
        return false;
    }
    way->way = line.at("way") == "direct" ? "direct" : "relay", way->why.clear();
    bool isFirst = false; // its first address is all that finds it again while the door is off, also when this host falls now
    if (const auto address = line.find("address"); address != line.end() && address->is_string()) isFirst = m_store.kept.addresses.insert_or_assign(pc, *address).second;
    if (kind == "way") return isFirst;
    way->number.reset();
    m_store.kept.seen[pc] = Now();
    SayTo(pc, {{"say", "hello"}, {"build", m_build}, {"number", m_store.Changes().size()}});
    SayCode(pc);
    m_meeting.SetOn(pc), m_lender.SetOn(pc), m_borrower.SetOn(pc), m_serving.SetOn(pc);
    return isFirst;
}

void Team::TakeWord(HostBase& host, const std::string& pc, const Json& word) {
    Members::Way* way = m_members.WayOf(pc);
    if (!way || !word.is_object()) return;
    const Json say = word.value("say", Json());
    if (say == "hello") {
        const Json number = word.value("number", Json());
        if (way->number || !number.is_number_unsigned()) return; // one for each connection
        way->number = number.get<size_t>();
        SendChanges(pc, *way);
    } else if (say == "changes") {
        const Json changes = word.value("changes", Json());
        if (!changes.is_array() || changes.empty() || changes.size() > kMostChanges || !std::ranges::all_of(changes, [](const Json& each) { return each.is_object() && each.contains("number") && each["number"].is_number_unsigned(); })) return;
        way->number = std::max(way->number.value_or(0), changes.back()["number"].get<size_t>());
        m_link.Say({{"do", "members"}, {"changes", changes}}); // which looks at each signature
    } else if (say == "code") {
        TakeCodeOf(host, pc, word);
    } else if (say == "asks-code") {
        SayCode(pc);
    } else if (say == "state" || say == "taken" || say == "project" || say == "asks-projects") {
        m_meeting.TakeWord(pc, word);
    } else if (say == "lend-make" || say == "lend-over" || (say == "lend-uses" && !word.contains("lines"))) {
        m_lender.TakeWord(pc, word);
    } else if (say == "lends" || say == "lend-state" || say == "lend-uses") {
        m_borrower.TakeWord(pc, word);
    }
}

void Team::SayTo(const std::string& pc, Json word) { m_link.Say({{"do", "send"}, {"to", pc}, {"line", std::move(word)}}); }

void Team::SendChanges(const std::string& pc, Members::Way& way) {
    const Json& changes = m_store.Changes();
    while (way.number && *way.number < changes.size()) {
        const size_t end = std::min(*way.number + kMostChanges, changes.size());
        SayTo(pc, {{"say", "changes"}, {"changes", Json(changes.begin() + static_cast<std::ptrdiff_t>(*way.number), changes.begin() + static_cast<std::ptrdiff_t>(end))}});
        way.number = end;
    }
}

void Team::RemoveNext() {
    while (!m_toRemove.empty()) {
        const std::string pc = std::move(m_toRemove.back());
        m_toRemove.pop_back();
        if (m_members.PersonOf(pc)) return m_link.Say({{"do", "change"}, {"change", "remove"}, {"key", pc}}); // or another owner was first
    }
    EndOrder();
}

} // namespace next::team
