#include "nexthost/services/press.h"
#include "nexthost/team/team.h"
#include <algorithm>
#include <charconv>

/// What the page asks of the network of a team. All of it is for a window, and what changes something also for the button that the
/// person pressed there.
namespace next::team {
namespace {

constexpr double kLongestWait = 30;
constexpr size_t kLongestServer = 253, kLongestName = 128;
constexpr int kHighestPort = 65535;
constexpr std::string_view kThisComputer = "127.0.0.1:";
constexpr HostRoles kForWindows = static_cast<HostRoles>(HostRole::Window);

std::string_view Trimmed(std::string_view text) {
    const size_t first = text.find_first_not_of(" \t\r\n"), last = text.find_last_not_of(" \t\r\n");
    return first == std::string_view::npos ? std::string_view() : text.substr(first, last - first + 1);
}

bool IsLetterOrDigit(char letter) { return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z'); }

/// The name of the server, without what the person may have typed around it. A check has its server on this computer.
std::string ServerOf(std::string_view typed, bool isCheck) {
    std::string_view server = Trimmed(typed);
    if (server.starts_with("https://")) server.remove_prefix(8);
    if (server.ends_with('/')) server.remove_suffix(1);
    if (isCheck && server.starts_with(kThisComputer)) {
        int port = 0;
        const std::string_view digits = server.substr(kThisComputer.size());
        const auto read = std::from_chars(digits.data(), digits.data() + digits.size(), port);
        if (read.ec == std::errc() && read.ptr == digits.data() + digits.size() && port > 0 && port <= kHighestPort) return std::string(server);
    }
    const bool isName = server.size() <= kLongestServer && server.contains('.') && !server.contains("..") && std::ranges::all_of(server, [](char letter) { return IsLetterOrDigit(letter) || letter == '.' || letter == '-'; }) && IsLetterOrDigit(server.front()) && IsLetterOrDigit(server.back());
    if (!isName) throw std::runtime_error("That is not the address of a server. It is a name such as relay.example.com, without a port");
    return std::string(server);
}

std::string NameFrom(const HostCall& call) {
    const std::string given = call.Get<std::string>("name", "");
    const std::string_view name = Trimmed(given);
    if (name.empty()) throw std::runtime_error("Type your name");
    if (name.size() > kLongestName || ShownName(name) != name) throw std::runtime_error("A name has at most 60 letters");
    return std::string(name);
}

void OpenSealed(const HostCall& call, Wiped& to) {
    const std::optional<std::string> bytes = FromHex(call.Get<std::string>("sealed", ""));
    if (!bytes || !Unseal(*bytes, to)) throw std::runtime_error("That was not sealed by a window of this user");
}

} // namespace

// ─── What the person pressed for ────────────────────────────────────────────

HostOperation Team::Pressed(const char* name, const char* help, const char* parameters, std::vector<std::string> required, std::function<void(const HostCall&)> check, std::function<Json(HostBase&, const HostCall&)> begin) {
    return {name, help, parameters, std::move(required), RemoteEffect::Changes, kForWindows,
        [this, check = std::move(check), begin = std::move(begin)](HostBase& host, HostCall& call) -> std::optional<Json> {
            if (!call.take) check(call), call.take = services::AskForPress(host, call, "Only the person changes the network of the team, with the button of the page Team");
            if (call.take().is_null()) return std::nullopt;
            if (call.notes.contains("hasBegun")) return Json::object();
            check(call); // another one can have come while the window was asked
            m_problem.clear();
            Json answer = begin(host, call);
            host.Wake(); // the page waits for the board
            if (!m_order) return answer;
            call.notes["hasBegun"] = true;
            call.take = [order = m_order]() -> Json {
                if (!order->isDone) return {};
                if (!order->problem.empty()) throw std::runtime_error(order->problem);
                return true;
            };
            return std::nullopt;
        },
        true};
}

void Team::CheckOrder() const {
    if (!m_isOn) throw std::runtime_error("The network of the team is turned off in the settings");
    if (m_order) throw std::runtime_error("One moment: the change before this one is not done yet");
}

void Team::CheckOwner(bool isForSecond) const {
    CheckOrder();
    if (m_state != State::Member) throw std::runtime_error("This PC is in no network");
    if (!m_members.IsAnyOwner() || (!isForSecond && m_members.Role() != "owner")) throw std::runtime_error(Sentence("no-right"));
    if (m_link.Now() != Link::State::On || m_door != true) throw std::runtime_error("The server does not answer, and without it the team does not change. Try again in a moment");
}

const Members::Person& Team::PersonOf(const HostCall& call) const {
    const Members::Person* person = m_members.Find(call.Get<std::string>("person", ""));
    if (!person) throw std::runtime_error("This person is not in the team any more");
    // A second owner is over the members and over their own PCs.
    if (m_members.Role() != "owner" && person->IsAnyOwner() && person != m_members.Me()) throw std::runtime_error(Sentence("no-right"));
    return *person;
}

std::vector<std::string> Team::PcsToRemove(const HostCall& call) const {
    const std::string only = call.Get<std::string>("id", "");
    std::vector<std::string> pcs;
    for (const Members::Pc& pc : PersonOf(call).pcs)
        if (only.empty() || pc.id == only) pcs.push_back(pc.id);
    if (pcs.empty()) throw std::runtime_error("This PC is not in the team any more");
    if (std::ranges::find(pcs, m_me) != pcs.end()) throw std::runtime_error("That is the PC in front of you. Leave the team with it");
    return pcs;
}

Json Team::Ask(const char* what, const Json& order) {
    OpenOrder(what);
    m_link.Say(order);
    return Json::object();
}

void Team::Make(HostBase& host, const HostCall& call) {
    const std::string server = ServerOf(call.Get<std::string>("server", ""), host.IsHidden());
    Wiped password;
    OpenSealed(call, password);
    if (password.text.empty()) throw std::runtime_error("Type the password of the server");
    if (m_state == State::Making) {
        // The same order, so that the network is not made twice.
        if (server != m_store.kept.server) throw std::runtime_error("The network is being made at " + m_store.kept.server + ". Stop that first");
    } else {
        std::string person;
        if (!AddRandomHex(6, person)) throw std::runtime_error("Windows gave no number for this person");
        Json order = {{"do", "make"}, {"person", person}, {"name", NameFrom(call)}, {"pc", m_pc}};
        const std::string relay = host.Team().relay;
        Begin(host, State::Making, {.stage = Stage::Making, .server = server, .relay = relay.empty() ? "https://" + server : relay});
        m_make = std::move(order);
    }
    OpenOrder("make");
    m_link.Say(m_make, "password", password.text);
}

void Team::Enter(HostBase& host, const HostCall& call) {
    const std::string name = NameFrom(call);
    Wiped code;
    OpenSealed(call, code);
    const std::string_view whole = Trimmed(code.text);
    const size_t slash = whole.rfind('/');
    const std::string_view letters = slash == std::string_view::npos ? std::string_view() : whole.substr(slash + 1);
    if (!IsLetters(letters)) throw std::runtime_error("That is not a code. It is the address of the server, a / and letters, all in one piece");
    Begin(host, State::Entering, {.stage = Stage::Entering, .server = ServerOf(whole.substr(0, slash), host.IsHidden())});
    OpenOrder("enter");
    m_link.Say({{"do", "enter"}, {"name", name}, {"pc", m_pc}}, "letters", letters);
}

Json Team::SealedCode() const {
    Wiped code;
    code.text.reserve(m_store.kept.server.size() + 1 + m_store.secrets.letters.text.size()); // no copy of it is left behind
    code.text.append(m_store.kept.server).append("/").append(m_store.secrets.letters.text);
    const std::string sealed = Seal(code);
    if (sealed.empty()) throw std::runtime_error("Windows did not seal the code");
    return {{"sealed", HexOf(sealed)}};
}

Json Team::Answer(const HostCall& call) {
    Json order = {{"do", "answer"}, {"knock", call.Get<std::string>("knock", "")}};
    if (call.Get<bool>("yes", false)) {
        std::string person = call.Get<std::string>("person", "");
        if (person.empty() && !AddRandomHex(6, person)) throw std::runtime_error("Windows gave no number for this person");
        order["person"] = person;
    }
    return Ask("answer", order);
}

Json Team::Remove(const HostCall& call) {
    std::vector<std::string> pcs = PcsToRemove(call);
    OpenOrder("remove");
    m_toRemove = std::move(pcs);
    RemoveNext();
    return Json::object();
}

Json Team::MakeSecond(const HostCall& call) {
    const Members::Person& person = PersonOf(call);
    const bool isSecond = call.Get<bool>("isSecond", false);
    if (isSecond == (person.role == "second")) return Json::object(); // another PC of the owner was first
    return Ask("second", {{"do", "change"}, {"change", isSecond ? "second" : "not-second"}, {"person", person.id}});
}

// ─── The list ───────────────────────────────────────────────────────────────

std::vector<HostOperation> Team::Operations() {
    const auto checkEnter = [this](const HostCall&) {
        CheckOrder();
        if (m_state != State::None) throw std::runtime_error("This PC is in a network already. Leave that one first");
    };
    const auto checkMake = [this, checkEnter](const HostCall& call) {
        if (m_state == State::Making) CheckOrder();
        else checkEnter(call);
    };
    const auto checkLeave = [this](const HostCall&) {
        if (m_state == State::None && !m_isBroken) throw std::runtime_error("This PC is in no network");
    };
    const auto checkOwners = [this](const HostCall&) { CheckOwner(true); };
    const auto checkCode = [this](const HostCall&) {
        CheckOrder();
        if (m_state != State::Member || !HasCode()) throw std::runtime_error("There is no code now. Make a new one");
    };
    const auto checkAnswer = [this](const HostCall& call) {
        CheckOwner(true);
        const std::string knock = call.Get<std::string>("knock", "");
        if (std::ranges::none_of(m_knocks, [&](const Json& each) { return each.at("knock") == knock; })) throw std::runtime_error("This knock is not there any more");
        if (call.Get<bool>("yes", false) && !call.Get<std::string>("person", "").empty()) PersonOf(call);
    };
    const auto checkRemove = [this](const HostCall& call) { CheckOwner(true), PcsToRemove(call); };
    const auto checkSecond = [this](const HostCall& call) {
        CheckOwner(false);
        if (&PersonOf(call) == m_members.Me()) throw std::runtime_error("You are the owner already");
    };
    const auto checkTakeOver = [this](const HostCall&) {
        CheckOwner(true);
        if (m_members.Role() != "second") throw std::runtime_error("You are the owner already");
    };
    std::vector<HostOperation> operations = {
        {"team.board", "What the page Team shows. With the number of the last one it waits until something changes.", R"({"after": {"type": "integer"}, "seconds": {"type": "number"}})", {}, RemoteEffect::Reads, kForWindows,
         [this](HostBase&, HostCall& call) -> std::optional<Json> {
             if (call.Get<long long>("after", 0) == m_version && call.seconds < std::min(kLongestWait, call.Get<double>("seconds", 0))) return std::nullopt;
             Json board = m_board;
             board["version"] = m_version;
             return board;
         }, true},
        Pressed("team.make", "Makes a network at the server of the person. The password is sealed by their window. Answers when the server did it.", R"({"press": {"type": "string"}, "server": {"type": "string"}, "name": {"type": "string"}, "sealed": {"type": "string"}})", {"press", "server", "name", "sealed"}, checkMake, [this](HostBase& host, const HostCall& call) { return Make(host, call), Json::object(); }),
        Pressed("team.enter", "Knocks at a network with a code, which is sealed by the window. Answers when the knock is at the server.", R"({"press": {"type": "string"}, "name": {"type": "string"}, "sealed": {"type": "string"}})", {"press", "name", "sealed"}, checkEnter, [this](HostBase& host, const HostCall& call) { return Enter(host, call), Json::object(); }),
        Pressed("team.leave", "Takes this PC out of its network, or stops the making, the entering or the waiting. Its key is deleted.", R"({"press": {"type": "string"}})", {"press"}, checkLeave, [this](HostBase&, const HostCall&) { return Leave({}, ""), Json::object(); }),
        Pressed("team.new-code", "Makes the code that lets people in. The one before counts no more.", R"({"press": {"type": "string"}})", {"press"}, checkOwners, [this](HostBase&, const HostCall&) { return Ask("new-code", {{"do", "new-code"}}); }),
        Pressed("team.code", "The code, sealed for a window of this user.", R"({"press": {"type": "string"}})", {"press"}, checkCode, [this](HostBase&, const HostCall&) { return SealedCode(); }),
        Pressed("team.no-code", "Ends the code. Who knocked with it is let in no more.", R"({"press": {"type": "string"}})", {"press"}, checkOwners, [this](HostBase&, const HostCall&) { return Ask("no-code", {{"do", "stop-code"}}); }),
        Pressed("team.answer", "Lets in who knocked, or not. With a person it is another PC of somebody who is in the team.", R"({"press": {"type": "string"}, "knock": {"type": "string"}, "yes": {"type": "boolean"}, "person": {"type": "string"}})", {"press", "knock", "yes"}, checkAnswer, [this](HostBase&, const HostCall& call) { return Answer(call); }),
        Pressed("team.remove", "Takes a person out of the team with all their PCs, or only the PC with this id.", R"({"press": {"type": "string"}, "person": {"type": "string"}, "id": {"type": "string"}})", {"press", "person"}, checkRemove, [this](HostBase&, const HostCall& call) { return Remove(call); }),
        Pressed("team.second", "Makes a person a second owner, or a member again.", R"({"press": {"type": "string"}, "person": {"type": "string"}, "isSecond": {"type": "boolean"}})", {"press", "person", "isSecond"}, checkSecond, [this](HostBase&, const HostCall& call) { return MakeSecond(call); }),
        Pressed("team.take-over", "A second owner takes the place of the owner, who is out of the team then.", R"({"press": {"type": "string"}})", {"press"}, checkTakeOver, [this](HostBase&, const HostCall&) { return Ask("take-over", {{"do", "change"}, {"change", "takes-over"}}); }),
        {"team.seen", "The person read why this PC is in no network.", "{}", {}, RemoteEffect::Changes, kForWindows,
         [this](HostBase& host, HostCall&) -> std::optional<Json> {
             m_store.SetNote({});
             if (!m_isBroken) m_problem.clear();
             host.Wake();
             return Json::object();
         }, true},
        {"team.start", "Starts the connection program again after it fell too often.", "{}", {}, RemoteEffect::Changes, kForWindows,
         [this](HostBase& host, HostCall&) -> std::optional<Json> {
             if (m_link.Now() == Link::State::Stopped) m_link.Start(host, true);
             return Json::object();
         }, true},
    };
    std::ranges::move(ProjectOperations(), std::back_inserter(operations));
    std::ranges::move(LendOperations(), std::back_inserter(operations));
    std::ranges::move(ServeOperations(), std::back_inserter(operations));
    return operations;
}

} // namespace next::team
