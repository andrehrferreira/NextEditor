#include "nexthost/phone/phone.h"
#include "agent/claude_link.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/press.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <memory>
#include <utility>
#include <windows.h>

namespace next {
namespace {

constexpr const char* kPart = "phone";
constexpr const char* kCookie = "nextphone";
constexpr double kTriesAgain = 5;
/// Seconds that a page waits for something new, less than any server between the two would.
constexpr double kLongestWait = 25;
/// Seconds between two looks at a conversation that a page shows.
constexpr double kLookEvery = 1;
constexpr double kLongestAnswer = 35, kLongestYes = 120;
constexpr size_t kLongestWords = 16000, kMostPictures = 6;
constexpr int64_t kCookieLasts = 400 * 24 * 3600;
constexpr const char* kNotPressed = "Only the person connects a phone, with the button in the window of the editor";

std::string NameOfComputer() {
    wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD size = std::size(name);
    if (!GetComputerNameW(name, &size)) return "This computer";
    std::string text;
    for (const wchar_t letter : std::wstring_view(name, size)) text += letter < 128 ? static_cast<char>(letter) : '?';
    return text;
}

/// A name for the list in the editor, from what the browser says of itself.
std::string DeviceName(const std::string& agent) {
    constexpr std::pair<const char*, const char*> kNames[] = {{"iPhone", "iPhone"}, {"iPad", "iPad"}, {"Android", "Android"}, {"Macintosh", "Mac"}, {"Windows", "Windows"}, {"Linux", "Linux"}};
    for (const auto& [part, name] : kNames)
        if (agent.contains(part)) return name;
    return "A browser";
}

/// The cookie that holds the token. Scripts cannot read it, and no other page can send it.
std::string CookieLine(const std::string& token, bool isLocal) {
    return std::format("set-cookie: {}={}; Path=/; Max-Age={}; HttpOnly; SameSite=Strict{}\r\n", kCookie, token, token.empty() ? 0 : kCookieLasts, isLocal ? "" : "; Secure");
}

/// A no with a status of HTTP.
struct Refusal : std::runtime_error {
    Refusal(int status, const std::string& why) : std::runtime_error(why), status(status) {}
    int status;
};

Json BodyOf(const PhoneRequest& request) {
    Json body = Json::parse(request.request.body, nullptr, false);
    if (!body.is_object()) throw Refusal(400, "That is not understood");
    return body;
}

const HostWindow& WindowOf(const HostBase& host, unsigned long process) {
    const auto found = std::ranges::find(host.Windows(), process, &HostWindow::process);
    if (found == host.Windows().end()) throw Refusal(410, "That editor is closed now");
    return *found;
}

const HostConversation& ConversationOf(const HostWindow& window, const std::string& session) {
    const auto found = session.empty() ? window.conversations.end() : std::ranges::find(window.conversations, session, &HostConversation::session);
    if (found == window.conversations.end()) throw Refusal(410, "That conversation is closed now");
    return *found;
}

} // namespace

/// A request of a page that did not get its answer yet.
struct Phone::Waiting : std::enable_shared_from_this<Phone::Waiting> {
    std::shared_ptr<PhoneRequest> request;
    enum class Kind { New, Pair, State, Look, Once } kind = Kind::New;
    double since = 0;
    std::string device;
    /// Of a browser that wants to be connected.
    std::string name, login;
    /// For a look at a conversation, which is done again until something is new.
    unsigned long process = 0;
    Json parameters;
    bool isAsking = false;
    double nextLook = 0;
    /// What the window said.
    bool hasSaid = false;
    Json said;
    std::string problem;
};

std::vector<HostOperation> Phone::Operations() {
    const auto of = [this](std::optional<Json> (Phone::*run)(HostBase&, HostCall&)) { return [this, run](HostBase& host, HostCall& call) { return (this->*run)(host, call); }; };
    constexpr auto kWindow = static_cast<HostRoles>(HostRole::Window);
    return {
        {"phone.state", "The page for the phone: its address, the phones that are connected, and the code that counts now.", R"({"looks": {"type": "boolean"}})", {}, RemoteEffect::Reads, kWindow, of(&Phone::GiveState), true},
        {"phone.code", "Makes the code that connects one phone.", R"({"press": {"type": "string"}})", {"press"}, RemoteEffect::Changes, kWindow, of(&Phone::MakeCode), true},
        {"phone.allow", "The person lets the browser that has the code see and answer the agents, or not.", R"({"press": {"type": "string"}, "isAllowed": {"type": "boolean"}})", {"press", "isAllowed"}, RemoteEffect::Changes, kWindow, of(&Phone::Allow), true},
        {"phone.share", "Gives the page to the devices of the person through Tailscale, or stops that.", R"({"press": {"type": "string"}, "isOn": {"type": "boolean"}})", {"press", "isOn"}, RemoteEffect::Changes, kWindow, of(&Phone::Share), true},
        {"phone.start", "Connects Tailscale and gives the page to the devices of the person, for an agent that was told to.", "{}", {}, RemoteEffect::Changes, kWindow, of(&Phone::Start), true},
        {"phone.forget", "Takes a phone away.", R"({"id": {"type": "string"}})", {"id"}, RemoteEffect::Changes, kWindow, of(&Phone::Forget), true},
    };
}

void Phone::Open(HostBase& host) {
    m_version = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    m_devices.Open(host.Store(kPart) / "devices.json");
    m_kept = host.Store(kPart) / "share.json";
    const Json kept = Json::parse(ReadFile(m_kept), nullptr, false);
    m_isGiven = FlagOf(kept, "isGiven"), m_lastHere = static_cast<unsigned short>(NumberOf(kept, "port"));
}

// ─── What the window of the editor asks ─────────────────────────────────────

std::optional<Json> Phone::GiveState(HostBase& host, HostCall& call) {
    if (call.Get("looks", false)) m_tailscale.Look();
    Json devices = Json::array();
    for (const PhoneDevice& each : m_devices.All()) devices.push_back({{"id", each.id}, {"name", each.name}, {"login", each.login}, {"paired", each.paired}, {"seen", each.seen}});
    const Tailscale::State& net = m_tailscale.Now();
    const Json asks = m_asking ? Json{{"name", m_asking->name}, {"login", m_asking->login}} : Json();
    return Json{{"asks", asks}, {"isOn", host.Setting("phone.enabled") != 0}, {"port", m_door.Port()}, {"problem", m_problem.empty() ? m_devices.Problem() : m_problem}, {"devices", std::move(devices)}, {"code", m_devices.Code()}, {"codeLeft", m_devices.CodeLeft()},
                {"tailscale", {{"isInstalled", net.isInstalled}, {"login", net.login}, {"address", m_tailscale.Address(m_door.Port() ? m_port : 0)}, {"canStart", net.canStart}, {"isShared", net.isShared}, {"isChanging", m_tailscale.IsChanging()}, {"problem", net.problem}, {"link", net.link}}}};
}

std::optional<Json> Phone::MakeCode(HostBase& host, HostCall& call) {
    if (!m_door.Port()) throw std::runtime_error("The page for the phone is off");
    if (!call.take) call.take = services::AskForPress(host, call, kNotPressed);
    if (call.take().is_null()) return std::nullopt;
    if (m_devices.NewCode().empty()) throw std::runtime_error("Windows could not make a code");
    return Json{{"code", m_devices.Code()}, {"codeLeft", m_devices.CodeLeft()}};
}

std::optional<Json> Phone::Allow(HostBase& host, HostCall& call) {
    if (!call.take) call.take = services::AskForPress(host, call, kNotPressed);
    if (call.take().is_null()) return std::nullopt;
    const std::shared_ptr<Waiting> asking = std::exchange(m_asking, nullptr);
    if (!asking) throw std::runtime_error("No phone waits any more. Make a new code");
    if (!call.Get("isAllowed", false)) return asking->request->Give({.status = 403, .body = {{"error", "The editor said no"}}}), Json::object();
    const std::string token = m_devices.Add(asking->name, asking->login);
    host.Log(LogLevel::Info, kPart, "The person connected a phone");
    asking->request->Give({.more = CookieLine(token, asking->request->isLocal)});
    return Json::object();
}

std::optional<Json> Phone::Share(HostBase& host, HostCall& call) {
    if (!m_door.Port()) throw std::runtime_error("The page for the phone is off");
    if (!call.take) call.take = services::AskForPress(host, call, kNotPressed);
    if (call.take().is_null()) return std::nullopt;
    m_isGiven = call.Get("isOn", false);
    Keep();
    m_tailscale.Share(host, Ports(), m_isGiven);
    return Json::object();
}

std::optional<Json> Phone::Start(HostBase& host, HostCall&) {
    if (!m_door.Port()) throw std::runtime_error("The page for the phone is off");
    if (m_tailscale.Now().isShared || m_tailscale.IsChanging()) return Json::object();
    m_isGiven = true;
    Keep();
    m_tailscale.Share(host, Ports(), true);
    return Json::object();
}

void Phone::Keep() {
    std::error_code failed;
    std::filesystem::create_directories(m_kept.parent_path(), failed);
    if (const std::string problem = WriteWhole(m_kept, Json{{"isGiven", m_isGiven}, {"port", m_lastHere}}.dump() + "\n"); !problem.empty()) m_problem = problem;
}

std::optional<Json> Phone::Forget(HostBase&, HostCall& call) {
    m_devices.Forget(call.Get<std::string>("id", ""));
    return Json::object();
}

void Phone::Describe(Json& status) const { status["phone"] = {{"port", m_door.Port()}, {"devices", m_devices.All().size()}, {"problem", m_problem}}; }

// ─── The page ───────────────────────────────────────────────────────────────

void Phone::Listen(HostBase& host) {
    const auto port = static_cast<unsigned short>(host.Setting("phone.port"));
    const bool isOn = host.Setting("phone.enabled") != 0;
    // Tailscale would go on giving a port at which nobody answers, or another program one day.
    if (m_door.Port() && (!isOn || m_port != port) && m_tailscale.Now().isShared && !m_tailscale.IsChanging()) m_tailscale.Share(host, Ports(), false);
    if (!isOn) return m_door.Close(), m_problem.clear(), void(m_nextTry = 0);
    if (m_door.Port() && m_port == port) return;
    if (m_port == port && SteadySeconds() < m_nextTry) return;
    m_port = port, m_nextTry = SteadySeconds() + kTriesAgain;
    const PhoneDoor::Take take = [inbox = m_inbox, &host](std::shared_ptr<PhoneRequest> request) {
        {
            const std::scoped_lock lock(inbox->mutex);
            inbox->requests.push_back(std::move(request));
        }
        host.Wake();
    };
    // Another program can have the port, and Windows keeps whole ranges for its containers. Then any free one will do: the address in
    // the network of the person stays the same.
    const bool isOpen = m_door.Open(port, take) || (m_lastHere && m_door.Open(m_lastHere, take)) || m_door.Open(0, take);
    m_problem = isOpen ? "" : "Windows gives the page no port of this computer";
    if (isOpen && std::exchange(m_lastHere, m_door.Port()) != m_door.Port()) Keep();
    m_tailscale.Look();
}

void Phone::Update(HostBase& host) {
    Listen(host);
    m_tailscale.Update(host, Ports(), m_isGiven);
    std::vector<std::shared_ptr<PhoneRequest>> arrived;
    {
        const std::scoped_lock lock(m_inbox->mutex);
        arrived.swap(m_inbox->requests);
    }
    for (std::shared_ptr<PhoneRequest>& request : arrived) m_waiting.push_back(std::make_shared<Waiting>()), m_waiting.back()->request = std::move(request), m_waiting.back()->since = SteadySeconds();
    if (m_asking && (m_asking->request->hasLeft || !std::ranges::contains(m_waiting, m_asking))) m_asking.reset();
    if (m_waiting.empty()) return;
    Renew(host);
    std::erase_if(m_waiting, [&](const std::shared_ptr<Waiting>& waiting) {
        if (waiting->request->hasLeft) return true;
        try {
            return Advance(host, *waiting);
        } catch (const Refusal& no) {
            waiting->request->Give({.status = no.status, .body = {{"error", no.what()}}});
        } catch (const std::exception& wrong) { waiting->request->Give({.status = 409, .body = {{"error", wrong.what()}}}); }
        return true;
    });
}

void Phone::Renew(HostBase& host) {
    Json windows = Json::array();
    for (const HostWindow& window : host.Windows()) {
        const auto said = window.report.find("conversations");
        windows.push_back({{"process", window.process}, {"project", window.project}, {"folder", window.folder}, {"inFront", window.report.value("inFront", false)}, {"conversations", said != window.report.end() && said->is_array() ? *said : Json::array()}});
    }
    Json state = {{"computer", NameOfComputer()}, {"windows", std::move(windows)}};
    if (state != m_state) m_state = std::move(state), ++m_version;
}

std::string Phone::LoginOf(const PhoneRequest& request) const {
    if (request.isLocal) return "";
    const std::string login = request.request.Header("tailscale-user-login"), &owner = m_tailscale.Now().login;
    if (owner.empty()) throw Refusal(503, "NextEditor is still looking at Tailscale. Try again in a moment");
    if (login != owner) throw Refusal(403, "Only the person of this computer sees this page");
    return login;
}

bool Phone::Advance(HostBase& host, Waiting& waiting) {
    if (waiting.kind == Waiting::Kind::New) Begin(host, waiting);
    const double now = SteadySeconds(), waited = now - waiting.since;
    PhoneRequest& request = *waiting.request;
    if (!waiting.device.empty() && !std::ranges::contains(m_devices.All(), waiting.device, &PhoneDevice::id) && waiting.kind != Waiting::Kind::New) throw Refusal(401, "This phone was taken away");
    switch (waiting.kind) {
    case Waiting::Kind::New: return true; // it has its answer
    case Waiting::Kind::Pair:
        if (m_asking.get() != &waiting) return true; // it has its answer
        if (waited > kLongestYes) throw Refusal(403, "Nobody said yes in the editor. Make a new code and try again");
        return false;
    case Waiting::Kind::State: {
        if (request.Query("after") == std::to_string(m_version) && waited < kLongestWait) return false;
        Json state = m_state;
        state["version"] = std::to_string(m_version), state["time"] = Now();
        request.Give({.body = std::move(state)});
        return true;
    }
    case Waiting::Kind::Look:
        if (waiting.hasSaid) {
            if (!waiting.problem.empty()) throw std::runtime_error(waiting.problem);
            if (!waiting.said.value("isSame", false) || waited >= kLongestWait) return request.Give({.body = std::move(waiting.said)}), true;
            waiting.hasSaid = false, waiting.nextLook = now + kLookEvery;
        }
        if (waiting.isAsking || now < waiting.nextLook) return false;
        WindowOf(host, waiting.process);
        break;
    case Waiting::Kind::Once:
        if (waiting.hasSaid) {
            if (!waiting.problem.empty()) throw std::runtime_error(waiting.problem);
            if (const std::optional<std::string> picture = services::FromBase64(TextOf(waiting.said, "data")); picture && !picture->empty()) return request.Give({.bytes = *picture, .type = TextOf(waiting.said, "media")}), true;
            return request.Give({.body = std::move(waiting.said)}), true;
        }
        if (waited > kLongestAnswer) throw std::runtime_error("That window did not answer in time");
        return false;
    }
    waiting.isAsking = true;
    Ask(host, waiting, waiting.process, "conversation", waiting.parameters);
    return false;
}

void Phone::Ask(HostBase& host, Waiting& waiting, unsigned long process, const char* method, Json parameters) {
    host.AskWindow(process, method, std::move(parameters), [kept = waiting.shared_from_this(), &host](const Json& answer, const std::string& problem) {
        kept->isAsking = false, kept->hasSaid = true, kept->said = answer, kept->problem = problem;
        host.Wake();
    });
}

void Phone::Begin(HostBase& host, Waiting& waiting) {
    PhoneRequest& request = *waiting.request;
    const std::string login = LoginOf(request), path = request.Path();
    const bool isPost = request.request.method == "POST";
    if (path == "/api/pair" && isPost) return Pair(waiting, login);
    const PhoneDevice* device = m_devices.Find(request.Cookie(kCookie), login);
    if (!device) throw Refusal(401, "This phone is not connected");
    waiting.device = device->id;
    if (isPost && path == "/api/leave") {
        m_devices.Forget(device->id);
        return request.Give({.more = CookieLine("", request.isLocal)});
    }
    if (isPost && path == "/api/answer") return Answer(host, waiting);
    if (isPost && path == "/api/say") return Say(host, waiting);
    if (isPost && path == "/api/stop") return Stop(host, waiting);
    if (isPost) throw Refusal(404, "There is nothing here");
    if (path == "/api/state") return void(waiting.kind = Waiting::Kind::State);
    if (path != "/api/conversation" && path != "/api/step" && path != "/api/picture") throw Refusal(404, "There is nothing here");
    waiting.process = std::strtoul(request.Query("process").c_str(), nullptr, 10);
    const std::string session = request.Query("session");
    ConversationOf(WindowOf(host, waiting.process), session);
    if (path == "/api/step") {
        waiting.kind = Waiting::Kind::Once;
        return Ask(host, waiting, waiting.process, "step", {{"session", session}, {"tool", request.Query("tool")}});
    }
    if (path == "/api/picture") {
        waiting.kind = Waiting::Kind::Once;
        return Ask(host, waiting, waiting.process, "picture", {{"session", session}, {"agent", request.Query("agent")}, {"tool", request.Query("tool")}, {"number", std::atoll(request.Query("number").c_str())}, {"index", std::max(0, std::atoi(request.Query("index").c_str()))}});
    }
    waiting.kind = Waiting::Kind::Look;
    waiting.parameters = {{"session", session}, {"agent", request.Query("agent")}, {"after", request.Query("after")}};
}

void Phone::Pair(Waiting& waiting, const std::string& login) {
    m_devices.TakeCode(TextOf(BodyOf(*waiting.request), "code"));
    if (m_asking) m_asking->request->Give({.status = 409, .body = {{"error", "Another one has a newer code"}}});
    waiting.kind = Waiting::Kind::Pair;
    waiting.name = DeviceName(waiting.request->request.Header("user-agent")), waiting.login = login;
    m_asking = waiting.shared_from_this();
}

void Phone::Answer(HostBase& host, Waiting& waiting) {
    const Json body = BodyOf(*waiting.request);
    const auto process = static_cast<unsigned long>(NumberOf(body, "process"));
    const std::string session = TextOf(body, "session"), id = TextOf(body, "id");
    const int choice = static_cast<int>(NumberOf(body, "choice", -1));
    const HostConversation& conversation = ConversationOf(WindowOf(host, process), session);
    if (!conversation.question || conversation.question->id != id) throw Refusal(409, "That question is not open any more");
    if (choice < 0 || choice >= static_cast<int>(conversation.question->choices.size())) throw Refusal(409, "That question has no such choice. The window has all of them");
    if (conversation.question->isRisky && choice == 0 && !FlagOf(body, "isSure")) throw Refusal(409, "Press once more to say yes to this");
    waiting.kind = Waiting::Kind::Once;
    host.Log(LogLevel::Info, kPart, "The phone " + waiting.device + " answered a question");
    // The window looks at the question again before it takes the answer.
    Ask(host, waiting, process, "answer_question", {{"session", session}, {"id", id}, {"choice", choice}});
}

void Phone::Say(HostBase& host, Waiting& waiting) {
    const Json body = BodyOf(*waiting.request);
    const auto process = static_cast<unsigned long>(NumberOf(body, "process"));
    const std::string session = TextOf(body, "session"), text = TextOf(body, "text");
    ConversationOf(WindowOf(host, process), session);
    const Json& pictures = PartOf(body, "pictures");
    const bool hasPictures = pictures.is_array() && !pictures.empty();
    if (hasPictures && pictures.size() > kMostPictures) throw Refusal(413, "Those are too many pictures");
    if (!hasPictures && text.find_first_not_of(" \t\r\n") == std::string::npos) throw Refusal(400, "There is nothing to say");
    if (text.size() > kLongestWords) throw Refusal(413, "That is too long");
    waiting.kind = Waiting::Kind::Once;
    host.Log(LogLevel::Info, kPart, "The phone " + waiting.device + " wrote to a conversation");
    Ask(host, waiting, process, "take_order", {{"session", session}, {"sentences", Json::array({{{"text", text}, {"source", "typed"}}})}, {"isConfirmed", true}, {"isFromPhone", true}, {"pictures", hasPictures ? pictures : Json::array()}});
}

void Phone::Stop(HostBase& host, Waiting& waiting) {
    const Json body = BodyOf(*waiting.request);
    const auto process = static_cast<unsigned long>(NumberOf(body, "process"));
    const std::string session = TextOf(body, "session");
    ConversationOf(WindowOf(host, process), session);
    waiting.kind = Waiting::Kind::Once;
    Ask(host, waiting, process, "stop_turn", {{"session", session}});
}

namespace {
const HostPartEntry kEntry(kPart, []() -> std::unique_ptr<HostPart> { return std::make_unique<Phone>(); });
}

} // namespace next
