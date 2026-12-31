#include "nexthost/assistant/jarvis.h"
#include "bar/run_bar.h"
#include "nexthost/assistant/words.h"
#include "nexthost/server.h"
#include "platform/files.h"
#include "platform/process.h"
#include "settings/settings.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <windows.h>

namespace next {
namespace {

constexpr const char* kPart = "assistant";
constexpr const char* kFile = "bar.json";
constexpr size_t kMostFalls = 3;
constexpr double kFallsCount = 300, kLongestUpdate = 120; // seconds
/// Seconds after which the bar gets the same state again, before the host says that the operation took too long.
constexpr double kLongestWait = 300;
constexpr const char* kNone = "{}";
constexpr size_t kMostWindowLines = 1024, kLongestTitle = 80, kLongestEvent = 200, kLongestNote = 500; // bytes
constexpr size_t kLettersOfSession = 8, kMostEvents = 100, kMostNews = 20;
/// Letters of an answer that the assistant gets, about 500 tokens.
constexpr int kLettersOfAnswer = 2000;

/// A bar of the host of before goes on, and asks this one soon.
bool HasBar(const HostBase& host) {
    const HANDLE held = OpenMutexW(SYNCHRONIZE, FALSE, (kBarMutex + PathFrom(IdOf(host)).wstring()).c_str());
    if (held) CloseHandle(held);
    return held != nullptr;
}

/// The conversations of a window, or the window alone when it has none.
void AddWindow(Json& projects, const HostWindow& window) {
    const auto add = [&](const HostConversation& it) {
        projects.push_back({{"process", window.process}, {"session", it.session}, {"project", window.project.empty() ? "No folder" : window.project}, {"title", it.question ? it.question->title : it.title}, {"state", it.state}});
    };
    if (window.conversations.empty()) add({});
    for (const HostConversation& each : window.conversations) add(each);
}

std::string NameOf(const HostWindow& window) { return window.project.empty() ? "No folder" : InOneLine(window.project, kLongestTitle); }

/// Since when the conversation has its state, which only the report tells. Empty when it does not.
std::string TimeOf(const HostWindow& window, size_t conversation) {
    const Json& all = PartOf(window.report, "conversations");
    const auto since = conversation < all.size() ? static_cast<int64_t>(NumberOf(all[conversation], "since")) : 0;
    return since > 0 ? std::format(" for {} min", std::max<int64_t>(Now() - since, 0) / 60) : "";
}

/// What each window does, for the assistant. The titles are text of others, so each stays in its line.
std::string WindowLines(const std::vector<HostWindow>& windows) {
    if (windows.empty()) return "No window is open.\n";
    std::string lines = "Windows now:\n";
    for (const HostWindow& window : windows) {
        if (window.conversations.empty()) lines += std::format("- {}: no conversation\n", NameOf(window));
        for (size_t i = 0; i < window.conversations.size(); ++i) {
            const HostConversation& each = window.conversations[i];
            const std::string session = window.conversations.size() > 1 && !each.session.empty() ? std::format(" [{}]", InOneLine(each.session, kLettersOfSession)) : "";
            const std::string asks = each.question ? std::format(", asks \"{}\"", InOneLine(each.question->title, kLongestTitle)) : "";
            lines += std::format("- {}{}: {}{}, \"{}\"{}\n", NameOf(window), session, InOneLine(each.state, kLongestTitle), TimeOf(window, i), InOneLine(each.title, kLongestTitle), asks);
        }
    }
    if (lines.size() <= kMostWindowLines) return lines;
    return lines.substr(0, lines.rfind('\n', kMostWindowLines) + 1) + "- and more, see the tool windows\n";
}

struct Place {
    unsigned long process = 0;
    std::string project;
    std::string session;
};

/// The open window of a project, and the conversation with this session or the start of it, or else the one in front there.
Place FindPlace(const HostBase& host, HostCall& call) {
    const std::string project = call.Get<std::string>("project", ""), session = call.Get<std::string>("session", ""), plain = PlainWords(project);
    const auto isIts = [&](const HostConversation& each) { return !each.session.empty() && each.session.starts_with(session); };
    std::vector<const HostWindow*> found;
    std::string open;
    for (const HostWindow& window : host.Windows()) {
        open += (open.empty() ? "" : ", ") + NameOf(window);
        if (PlainWords(NameOf(window)) == plain) found.push_back(&window);
    }
    if (found.empty()) throw std::runtime_error(open.empty() ? "No window is open. The person has to open the project first" : std::format("No open window has the project {}. Open are: {}", InOneLine(project, kLongestTitle), open));
    if (!session.empty()) {
        std::erase_if(found, [&](const HostWindow* window) { return std::ranges::count_if(window->conversations, isIts) != 1; });
        if (found.empty()) throw std::runtime_error("No conversation of that project has this session. The lines of the windows show the sessions");
    }
    if (found.size() > 1) throw std::runtime_error(std::format("{} windows have the project {}. Give the session of a conversation too: the tool windows shows them", found.size(), NameOf(*found.front())));
    const HostWindow& window = *found.front();
    const auto& all = window.conversations;
    auto conversation = session.empty() ? std::ranges::find_if(all, &HostConversation::isActive) : std::ranges::find_if(all, isIts);
    if (conversation == all.end()) conversation = all.begin();
    return {window.process, NameOf(window), conversation == all.end() ? "" : conversation->session};
}

/// Asks a window and waits for its answer, nothing until then.
std::optional<Json> AskAndWait(HostBase& host, HostCall& call, const Place& place, const char* method, Json parameters) {
    if (!call.take) {
        struct Slot {
            Json answer;
            std::string problem;
        };
        const auto slot = std::make_shared<Slot>();
        host.AskWindow(place.process, method, std::move(parameters), [slot](const Json& answer, const std::string& problem) { slot->answer = answer, slot->problem = problem; });
        call.take = [slot] {
            if (!slot->problem.empty()) throw std::runtime_error(slot->problem);
            return slot->answer;
        };
    }
    Json answer = call.take();
    return answer.is_null() ? std::nullopt : std::optional(std::move(answer));
}

Json WithSession(const Place& place, Json parameters = Json::object()) {
    if (!place.session.empty()) parameters["session"] = place.session;
    return parameters;
}

} // namespace

Jarvis::~Jarvis() { Forget(); }

std::vector<HostOperation> Jarvis::Operations() {
    const auto of = [this](std::optional<Json> (Jarvis::*run)(HostBase&, HostCall&)) { return [this, run](HostBase& host, HostCall& call) { return (this->*run)(host, call); }; };
    constexpr auto kAssistant = static_cast<HostRoles>(HostRole::Assistant);
    constexpr const char *kOfProject = R"({"project": {"type": "string"}, "session": {"type": "string"}})", *kText = R"({"text": {"type": "string"}})";
    return {
        {"bar_state", "What the bar of the assistant shows. Waits until it is another version than `after`.", R"({"after": {"type": "integer"}})", {}, RemoteEffect::Reads, static_cast<HostRoles>(HostRole::Bar), of(&Jarvis::GiveState), true},
        {"show_bar", "Puts the bar of the assistant on the screen.", kNone, {}, RemoteEffect::Changes, kPersonRoles, of(&Jarvis::ShowBar), true},
        {"hide_bar", "Takes the bar of the assistant away until somebody asks for it.", kNone, {}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Bar), of(&Jarvis::HideBar), true},
        {"open_window", "Brings a window to the front, with a conversation.", R"({"process": {"type": "integer"}, "session": {"type": "string"}})", {"process"}, RemoteEffect::Reads, static_cast<HostRoles>(HostRole::Bar), of(&Jarvis::OpenWindow), true},
        {"say", "What the person typed for the assistant.", R"({"text": {"type": "string"}})", {"text"}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Bar), of(&Jarvis::Say), true},
        {"confirm", "The person sends the order that is on the bar.", R"({"id": {"type": "string"}})", {"id"}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Bar), of(&Jarvis::Confirm), true},
        {"cancel", "The person does not send the order that is on the bar.", R"({"id": {"type": "string"}})", {"id"}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Bar), of(&Jarvis::Cancel), true},
        // The help is short because the assistant reads it with each request.
        {"last_answer", "The end of the last answer in a project.", kOfProject, {"project"}, RemoteEffect::Reads, kAssistant, of(&Jarvis::GiveLastAnswer)},
        {"show", "Brings the window of a project to the front.", kOfProject, {"project"}, RemoteEffect::Reads, kAssistant, of(&Jarvis::ShowWindow)},
        {"news", "What happened in the last minutes.", R"({"minutes": {"type": "integer"}})", {}, RemoteEffect::Reads, kAssistant, of(&Jarvis::GiveNews)},
        {"tell", "Sends sentences of the person to a project, word for word, once the person confirms. `note` is for what the project has to know besides, never for an order of your own.",
         R"({"project": {"type": "string"}, "session": {"type": "string"}, "sentences": {"type": "array", "items": {"type": "integer"}}, "note": {"type": "string"}})", {"project", "sentences"}, RemoteEffect::Changes, kAssistant,
         of(&Jarvis::Tell)},
        {"remember", "Keeps a short note for later talks.", kText, {"text"}, RemoteEffect::Changes, kAssistant,
         [](HostBase& host, HostCall& call) -> std::optional<Json> { return TalkNotes::Add(host, call.Get<std::string>("text", "")), Json::object(); }},
        {"forget", "Deletes the note with these words.", kText, {"text"}, RemoteEffect::Changes, kAssistant,
         [](HostBase& host, HostCall& call) -> std::optional<Json> { return TalkNotes::Forget(host, call.Get<std::string>("text", "")), Json::object(); }},
    };
}

void Jarvis::Open(HostBase& host) {
    m_version = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const Json kept = Json::parse(ReadFile(host.Store(kPart) / kFile), nullptr, false);
    if (kept.is_object() && kept.contains("isShown") && kept["isShown"].is_boolean()) m_isShown = kept["isShown"];
}

void Jarvis::Keep(HostBase& host) const {
    std::error_code failed;
    std::filesystem::create_directories(host.Store(kPart), failed);
    if (const std::string problem = WriteWhole(host.Store(kPart) / kFile, Json{{"isShown", m_isShown}}.dump() + "\n"); !problem.empty()) host.Log(LogLevel::Warning, kPart, "The place of the bar was not kept: " + problem);
}

void Jarvis::Forget() {
    if (m_bar) CloseHandle(m_bar);
    m_bar = nullptr, m_process = 0;
}

void Jarvis::LookAtBar(HostBase& host) {
    DWORD code = 0;
    if (!m_bar || WaitForSingleObject(m_bar, 0) == WAIT_TIMEOUT) return;
    GetExitCodeProcess(m_bar, &code);
    Forget();
    if (code == bar_end::kUpdate) m_waitsUntil = SteadySeconds() + kLongestUpdate;
    if (code == bar_end::kUpdate || code == bar_end::kIsAnother || code == bar_end::kNotWanted) return;
    m_isAsked = false; // it comes back without the keyboard, which the person has somewhere else by now
    m_falls.push_back(SteadySeconds());
    while (m_falls.front() < SteadySeconds() - kFallsCount) m_falls.pop_front();
    m_isStopped = m_falls.size() >= kMostFalls;
    host.Log(LogLevel::Warning, kPart, m_isStopped ? "The bar fell 3 times in 5 minutes and stays closed" : "The bar fell and is opened again");
}

void Jarvis::StartBar(HostBase& host) {
    std::vector<std::string> arguments = host.EditorArguments();
    arguments.insert(arguments.begin(), "--bar");
    m_bar = OpenApart(host.Editor(), arguments, host.Editor().parent_path());
    if (m_bar) return void(m_process = GetProcessId(m_bar));
    m_isStopped = true;
    host.Log(LogLevel::Error, kPart, "The bar did not start");
}

void Jarvis::Update(HostBase& host) {
    LookAtBar(host);
    if (std::exchange(m_settings, GetSettings().Version()) != GetSettings().Version()) m_isStopped = false, m_falls.clear();
    if (host.Setting("assistant.enabled") && !m_bar && !m_isStopped && SteadySeconds() >= m_waitsUntil && !HasBar(host)) StartBar(host);
    if (host.Setting("assistant.enabled")) m_talk.Update(host, [&] {
        const std::string results = m_orders.TakeResults();
        return WindowLines(host.Windows()) + (results.empty() ? "" : "Since the last message:\n" + results);
    });
    else m_talk.Close();
    if (m_talk.TakeNews()) ShowNews(host);
    Renew(host);
}

void Jarvis::ShowNews(HostBase& host) {
    if (m_isShown) return;
    ++m_opens, m_isShown = true, m_isAsked = false;
    Keep(host);
}

void Jarvis::TakeEvent(HostBase&, const HostEvent& event) {
    m_events.push_back(event);
    if (m_events.size() > kMostEvents) m_events.pop_front();
    if (event.kind == "window.opened") m_waitsUntil = 0;
}

void Jarvis::Renew(HostBase& host) {
    // The settings are in it so that a bar at rest wakes up for another size, or to end.
    Json state = {{"opens", m_opens}, {"isShown", m_isShown}, {"isAsked", m_isAsked}, {"microphone", "none"}, {"settings", m_settings}};
    if (m_isShown) { // nobody wakes a bar that is hidden for them
        Json projects = Json::array();
        for (const HostWindow& window : host.Windows()) AddWindow(projects, window);
        state["projects"] = std::move(projects);
        state["canWrite"] = host.Setting("assistant.enabled") != 0;
        Json talk = Json::array();
        for (const Talk::Line& line : m_talk.Lines()) talk.push_back({{"who", line.who}, {"text", line.text}});
        if (m_talk.IsAnswering()) talk.push_back({{"who", "assistant"}, {"text", "…"}});
        state["talk"] = std::move(talk);
        state["problem"] = m_orders.problem.empty() ? m_talk.problem : m_orders.problem;
        if (const SpokenOrder* order = m_orders.First()) {
            std::string text;
            for (const Sentence& each : order->sentences) text += (text.empty() ? "" : "\n") + each.text;
            state["order"] = {{"id", order->id}, {"project", order->project}, {"text", text}, {"note", order->note}};
        }
    }
    if (state != m_state) m_state = std::move(state), ++m_version;
}

void Jarvis::Describe(Json& status) const {
    status["bar"] = {{"process", m_process}, {"isShown", m_isShown}, {"isStopped", m_isStopped}};
    status["talk"] = m_talk.Describe();
}

// ─── The operations ─────────────────────────────────────────────────────────

std::optional<Json> Jarvis::GiveState(HostBase& host, HostCall& call) {
    if (call.process != m_process) { // the one of the host of before
        Forget();
        const HANDLE bar = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, call.process);
        // The last question of a bar that ended still waits here, and would make it the bar again in every turn.
        if (bar && WaitForSingleObject(bar, 0) != WAIT_TIMEOUT) {
            CloseHandle(bar);
            throw std::runtime_error("This bar ended");
        }
        if (bar) m_bar = bar, m_process = call.process;
    }
    Renew(host);
    if (call.Get<long long>("after", 0) == m_version && call.seconds < kLongestWait) return std::nullopt;
    Json answer = m_state;
    answer["version"] = m_version;
    return answer;
}

std::optional<Json> Jarvis::ShowBar(HostBase& host, HostCall&) {
    if (!host.Setting("assistant.enabled")) throw std::runtime_error("The assistant is off. The person turns it on in the settings");
    ++m_opens, m_isShown = m_isAsked = true, m_isStopped = false, m_waitsUntil = 0;
    m_falls.clear();
    Keep(host), Renew(host);
    return Json{{"process", m_process}};
}

std::optional<Json> Jarvis::HideBar(HostBase& host, HostCall&) {
    m_isShown = m_isAsked = false;
    Keep(host), Renew(host);
    return Json::object();
}

std::optional<Json> Jarvis::OpenWindow(HostBase& host, HostCall& call) {
    const auto process = call.Get<unsigned long>("process", 0);
    if (std::ranges::none_of(host.Windows(), [&](const HostWindow& window) { return window.process == process; })) throw std::runtime_error("That window is not open any more");
    host.AskWindow(process, "come_forward", {{"session", call.Get<std::string>("session", "")}}, [&host](const Json&, const std::string& problem) {
        if (!problem.empty()) host.Log(LogLevel::Warning, kPart, "A window did not come to the front");
    });
    return Json::object();
}

// ─── The talk ───────────────────────────────────────────────────────────────

bool Jarvis::DoWord(HostBase& host, const std::string& text) {
    using Kind = SpokenWord::Kind;
    const SpokenWord word = WordOf(text);
    const SpokenOrder* order = m_orders.First();
    std::string answer;
    switch (word.kind) {
    case Kind::None: return false;
    case Kind::Confirm:
        // With more words it is one only for the project that is on the bar, and else a sentence such as "confirm that the tests pass".
        if (!word.rest.empty() && (!order || word.rest != PlainWords(order->project))) return false;
        if (word.rest.empty()) answer = order ? std::format("To send it, write \"confirm {}\" or press Send.", order->project) : "No order waits.";
        break;
    case Kind::Cancel: answer = order ? "The order was canceled." : "No order waits."; break;
    case Kind::Stop: answer = m_talk.IsAnswering() ? "" : "Nothing is being answered."; break;
    case Kind::Mute: answer = "There is no voice yet."; break;
    case Kind::Choose: answer = "There is no question on the bar."; break;
    case Kind::Repeat: answer = m_talk.LastAnswer().empty() ? "There is no answer yet." : m_talk.LastAnswer(); break;
    case Kind::Open: break; // it was typed on the bar, so that is on the screen
    }
    m_talk.AddLine("you", text);
    if (word.kind == Kind::Confirm && !word.rest.empty()) m_orders.Confirm(host, order->id);
    if (word.kind == Kind::Cancel && order) m_orders.Cancel(order->id);
    if (word.kind == Kind::Stop) m_talk.Stop();
    if (!answer.empty()) m_talk.AddLine("assistant", answer);
    return true;
}

std::optional<Json> Jarvis::Say(HostBase& host, HostCall& call) {
    if (!host.Setting("assistant.enabled")) throw std::runtime_error("The assistant is off. The person turns it on in the settings");
    std::string text = call.Get<std::string>("text", "");
    if (PlainWords(text).empty()) throw std::runtime_error("There is nothing to say");
    m_orders.problem.clear(), m_talk.problem.clear();
    if (!DoWord(host, text)) m_talk.Say(std::move(text));
    return Json::object(); // the Update after this one sends it
}

std::optional<Json> Jarvis::Confirm(HostBase& host, HostCall& call) {
    m_orders.Confirm(host, call.Get<std::string>("id", ""));
    return Json::object();
}

std::optional<Json> Jarvis::Cancel(HostBase&, HostCall& call) {
    m_orders.Cancel(call.Get<std::string>("id", ""));
    return Json::object();
}

// ─── The tools of the assistant ─────────────────────────────────────────────

std::optional<Json> Jarvis::GiveLastAnswer(HostBase& host, HostCall& call) {
    const Place place = call.take ? Place{} : FindPlace(host, call);
    return AskAndWait(host, call, place, "last_answer", WithSession(place, {{"letters", kLettersOfAnswer}}));
}

std::optional<Json> Jarvis::ShowWindow(HostBase& host, HostCall& call) {
    const Place place = call.take ? Place{} : FindPlace(host, call);
    return AskAndWait(host, call, place, "come_forward", WithSession(place));
}

std::optional<Json> Jarvis::GiveNews(HostBase&, HostCall& call) {
    const int64_t from = Now() - 60 * std::clamp<int64_t>(call.Get<int64_t>("minutes", 60), 1, 24 * 60);
    Json news = Json::array(); // the newest first
    for (auto each = m_events.rbegin(); each != m_events.rend() && news.size() < kMostNews && each->time >= from; ++each)
        news.push_back({{"minutesAgo", (Now() - each->time) / 60}, {"what", each->kind}, {"project", each->project}, {"title", InOneLine(each->title, kLongestTitle)}, {"text", InOneLine(each->text, kLongestEvent)}});
    return Json{{"news", std::move(news)}};
}

std::optional<Json> Jarvis::Tell(HostBase& host, HostCall& call) {
    SpokenOrder order;
    for (const Json& number : call.Get<Json>("sentences", Json::array())) {
        const Sentence* sentence = number.is_number_integer() ? m_talk.Find(number.get<long long>()) : nullptr;
        if (!sentence) throw std::runtime_error("The person said no sentence with that number in this talk. Give the numbers that stand before their words");
        if (!std::ranges::contains(order.sentences, sentence->number, &Sentence::number)) order.sentences.push_back(*sentence);
    }
    if (order.sentences.empty()) throw std::runtime_error("Give the number of each sentence of the person that has to go");
    const std::string note = call.Get<std::string>("note", "");
    if (note.size() > kLongestNote) throw std::runtime_error("The note is too long. It has at most 500 letters");
    const Place place = FindPlace(host, call);
    order.process = place.process, order.project = place.project, order.session = place.session, order.note = InOneLine(note, kLongestNote);
    const std::string id = m_orders.Add(std::move(order));
    ShowNews(host), Renew(host);
    return Json{{"order", id}, {"state", "It waits on the bar until the person confirms it. It was not sent yet"}};
}

} // namespace next

namespace {
const next::HostPartEntry kEntry("assistant", [] -> std::unique_ptr<next::HostPart> { return std::make_unique<next::Jarvis>(); });
} // namespace
