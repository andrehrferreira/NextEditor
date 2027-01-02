#include "agent/agent_words.h"
#include "agent/pictures.h"
#include "agent/relay.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "remote/host_asks.h"
#include "remote/host_link.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include "update/update.h"
#include <algorithm>
#include <chrono>
#include <iterator>
#include <stdexcept>

/// What this window tells the host about itself, and what the host asks of it. See docs/specs/nexthost.md.
namespace next {
namespace {

constexpr size_t kAnswerInReport = 300, kLongestAnswer = 4000;
/// Of what a question is about, in the report.
constexpr size_t kLongestDetail = 2000;
constexpr const char *kPermission = "permission", *kPlan = "plan", *kChoice = "choice";

int64_t Seconds() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

bool IsInsideLetter(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) == 0x80; }
std::string End(const std::string& text, size_t most) {
    if (text.size() <= most) return text;
    size_t from = text.size() - most;
    while (from < text.size() && IsInsideLetter(text[from])) ++from;
    return "…" + text.substr(from);
}

const ChatEntry* LastAnswer(const Conversation& tab) {
    const std::vector<ChatEntry>& entries = tab.Lines().Entries();
    const auto last = std::ranges::find_if(entries.rbegin(), entries.rend(), [](const ChatEntry& entry) { return entry.kind == ChatEntry::Kind::Text; });
    return last == entries.rend() ? nullptr : &*last;
}

// ─── A question ─────────────────────────────────────────────────────────────

/// A file of the project that is not one of its settings, whose names begin with a dot.
bool IsOrdinaryFile(const App& app, const std::string& path) {
    if (path.empty() || !app.HasFolder()) return false;
    const std::filesystem::path inside = app.Resolve(path).lexically_normal().lexically_relative(app.folder.lexically_normal());
    return !inside.empty() && inside.is_relative() && std::ranges::none_of(inside, [](const std::filesystem::path& part) { return PathText(part).starts_with('.'); });
}

/// A command of one of these kinds that names nothing outside of the folder only looks, builds or tests.
bool IsOrdinaryCommand(const std::string& command) {
    constexpr std::string_view kOrdinary[] = {"git status", "git diff", "git log", "git show", "ls", "dir", "cat", "grep", "wc", "zig build", "npm test", "cargo build", "cargo test", "pytest"};
    if (command.find_first_of(";|&<>$`\"'()~:%\\\n") != std::string::npos || command.contains("..") || command.contains(" /") || command.contains("--output")) return false;
    return std::ranges::any_of(kOrdinary, [&](std::string_view known) { return command == known || command.starts_with(std::string(known) + " "); });
}

/// If the answer needs the hand of the person, and a word is not enough. What nobody knows is a risk.
bool IsRisky(const App& app, const Question& question, const AgentUse& words) {
    if (question.tool == "AskUserQuestion" || question.tool == "ExitPlanMode") return false;
    if (!words.warning.empty()) return true;
    if (question.tool == "Bash" || question.tool == "PowerShell") return !IsOrdinaryCommand(TextOf(question.input, "command"));
    if (question.tool == "Read" || ChangesFile(question.tool)) return !IsOrdinaryFile(app, FileOf(question.input));
    return !IsOwnTool(question.tool) || EffectOf(question.tool, question.input) == AgentEffect::Reaches;
}

/// The only question of a list whose answer is one of its options. The others are answered in the window.
const Json* OnlyPart(const Question& question) {
    const Json& parts = PartOf(question.input, "questions");
    return parts.is_array() && parts.size() == 1 && !FlagOf(parts[0], "multiSelect") && PartOf(parts[0], "options").is_array() ? &parts[0] : nullptr;
}

/// Only yes and no for this one time: what allows more from now on is chosen in the window.
std::vector<std::string> ChoicesOf(const Question& question) {
    if (question.tool == "ExitPlanMode") return {"Yes, and ask before each edit", "No, keep planning"};
    if (question.tool != "AskUserQuestion") return {"Yes", "No"};
    std::vector<std::string> choices;
    if (const Json* part = OnlyPart(question))
        for (const Json& option : PartOf(*part, "options")) choices.push_back(TextOf(option, "label"));
    return choices;
}

} // namespace

std::string Start(std::string text, size_t most) {
    if (text.size() <= most) return text;
    while (most && IsInsideLetter(text[most])) --most;
    return text.substr(0, most) + "…";
}

Json DescribeQuestion(const App& app, const Conversation& tab, size_t longest) {
    const Question& question = tab.Questions().front();
    const bool isAsked = question.tool == "AskUserQuestion", isPlan = question.tool == "ExitPlanMode";
    const AgentUse words = DescribeUse(app, question.tool, question.input);
    std::string title = words.title.empty() ? question.tool : words.title, detail;
    if (isAsked) {
        const Json& parts = PartOf(question.input, "questions");
        title = parts.is_array() && !parts.empty() ? TextOf(parts[0], "question") : "Claude has a question";
    } else if (isPlan) {
        title = "Accept this plan?", detail = TextOf(question.input, "plan");
    } else if (detail = TextOf(question.input, "command"); detail.empty()) {
        for (const std::string& line : words.lines) detail += (detail.empty() ? "" : "\n") + line;
    }
    // Nobody says yes by voice to what they do not see whole.
    const bool isWhole = detail.size() <= longest;
    const bool isRisky = IsRisky(app, question, words) || (!isPlan && !isWhole);
    Json json = {{"id", question.Handle()}, {"kind", isAsked ? kChoice : isPlan ? kPlan : kPermission}, {"title", title}, {"detail", Start(detail, longest)}, {"choices", ChoicesOf(question)}, {"isRisky", isRisky}, {"isWhole", isWhole}};
    if (const ChatEntry* agent = tab.Lines().AgentOf(question.id)) json["agent"] = AgentNameOf(agent->tool), json["agentTool"] = agent->tool.id;
    return json;
}

// ─── What the host asks ─────────────────────────────────────────────────────

void CheckHost(const App& app, const RemoteCall& call) {
    if (!call.process || call.process != app.link.Process()) throw std::runtime_error("Only the host of the editor asks for this");
}

Conversation& Asked(App& app, const RemoteCall& call) {
    CheckHost(app, call);
    const std::string session = call.Get<std::string>("session", "");
    if (session.empty()) return app.chat.Active();
    for (const auto& tab : app.chat.Tabs())
        if (tab->Session() == session) return *tab;
    throw std::runtime_error("No open conversation here has the session " + session);
}

namespace {

/// How a JPEG begins in base64.
constexpr std::string_view kJpeg = "/9j/";

std::optional<Json> AnswerQuestion(App& app, RemoteCall& call) {
    Conversation& tab = Asked(app, call);
    const std::string id = call.Get<std::string>("id", "");
    if (tab.Questions().empty() || tab.Questions().front().Handle() != id) throw std::runtime_error("That question is not open any more");
    const Question& question = tab.Questions().front();
    const std::vector<std::string> choices = ChoicesOf(question);
    const int choice = call.Get<int>("choice", -1);
    if (choice < 0 || choice >= static_cast<int>(choices.size())) throw std::runtime_error("That question has no such choice. The window has all of them");
    if (question.tool == "AskUserQuestion") {
        Json input = question.input;
        input["answers"] = {{TextOf(*OnlyPart(question), "question"), choices[static_cast<size_t>(choice)]}};
        tab.Allow(0, nullptr, input);
    } else if (choice == 1) {
        tab.Refuse(0, "");
    } else {
        tab.Allow(0, question.tool == "ExitPlanMode" ? Json::array({{{"type", "setMode"}, {"mode", "default"}, {"destination", "session"}}}) : Json(), nullptr);
    }
    app.Log(LogLevel::Info, "Host", "The person answered a question of a conversation from outside of this window");
    return Json::object();
}

std::optional<Json> GiveLastAnswer(App& app, RemoteCall& call) {
    const ChatEntry* answer = LastAnswer(Asked(app, call));
    if (!answer) return Json{{"text", ""}, {"time", 0}};
    return Json{{"text", End(answer->text, static_cast<size_t>(std::clamp(call.Get<int>("letters", kLongestAnswer), 1, static_cast<int>(kLongestAnswer))))}, {"time", answer->time}};
}

std::optional<Json> ComeForward(App& app, RemoteCall& call) {
    const Conversation& tab = Asked(app, call);
    if (call.Has("session")) {
        const auto place = std::ranges::find_if(app.chat.Tabs(), [&](const auto& each) { return each.get() == &tab; });
        app.chat.Show(static_cast<size_t>(place - app.chat.Tabs().begin()));
        app.chat.Focus(app);
    }
    if (!ShowOwnWindow()) app.host.CallPerson();
    return Json::object();
}

std::optional<Json> TakeOrder(App& app, RemoteCall& call) {
    Conversation& tab = Asked(app, call);
    CarriedOrder order{.words = "", .note = call.Get<std::string>("note", ""), .isConfirmed = call.Get<bool>("isConfirmed", false), .isByVoice = call.Get<bool>("isByVoice", false), .isFromPhone = call.Get<bool>("isFromPhone", false)};
    for (const Json& each : call.Get<Json>("sentences", Json::array())) {
        order.words += (order.words.empty() ? "" : "\n") + TextOf(each, "text");
        order.isHeard |= TextOf(each, "by") == "voice";
    }
    std::vector<Attachment> pictures;
    for (const Json& each : call.Get<Json>("pictures", Json::array())) {
        std::optional<Attachment> picture = each.is_string() ? PictureFromBase64(each.get<std::string>(), "Picture") : std::nullopt;
        if (!picture) throw std::runtime_error("That picture cannot be read");
        if (const std::string& data = each.get_ref<const std::string&>(); data.starts_with(kJpeg)) picture->data = data, picture->media = "image/jpeg"; // a photo is many times larger as a PNG
        pictures.push_back(std::move(*picture));
    }
    if (order.words.find_first_not_of(" \t\r\n") == std::string::npos) {
        if (pictures.empty()) throw std::runtime_error("The order has no words of the person");
        order.words = "[picture]";
    }
    Json taken = app.chat.TakeOrder(app, tab, order, std::move(pictures));
    app.Log(LogLevel::Info, "Host", order.isFromPhone ? "The person wrote to a conversation from the phone" : "The person sent an order to a conversation from the bar of the assistant");
    return taken;
}

std::optional<Json> TakePress(App& app, RemoteCall& call) {
    CheckHost(app, call);
    const std::string press = call.Get<std::string>("press", "");
    return Json{{"isPressed", app.keyImport.TakePress(press) || app.programAccess.TakePress(press) || app.ownScript.TakePress(press) || app.weekLimit.TakePress(press) || app.team.TakePress(press) || app.phone.TakePress(press) || app.bots.TakePress(press)}};
}

} // namespace

/// The last turn did not come to its end by itself.
static bool HasFailed(const Conversation& tab) {
    if (tab.CanContinue() || tab.WasCutOff()) return true;
    const std::vector<ChatEntry>& all = tab.Lines().Entries();
    return !all.empty() && all.back().kind == ChatEntry::Kind::Problem;
}

/// The last words that it got are those of a bot. The notice of an agent that ended is nobody's word.
static bool IsOfBot(const Conversation& tab) {
    const std::vector<ChatEntry>& all = tab.Lines().Entries();
    const auto last = std::find_if(all.rbegin(), all.rend(), [](const ChatEntry& entry) { return entry.kind == ChatEntry::Kind::Person || (entry.kind == ChatEntry::Kind::Relayed && entry.from.starts_with(kBotName)); });
    return last != all.rend() && last->kind == ChatEntry::Kind::Relayed;
}

Json HostLink::ReportOf(App& app) {
    Json conversations = Json::array();
    const Json known = app.chat.Describe();
    std::map<const Conversation*, Since> since;
    for (size_t i = 0; i < app.chat.Tabs().size(); ++i) {
        const Conversation& tab = *app.chat.Tabs()[i];
        const Json& about = known[i];
        const std::string state = about["state"];
        const auto before = m_since.find(&tab);
        const Since now = before != m_since.end() && before->second.state == state ? before->second : Since{state, Seconds()};
        since[&tab] = now;
        const TokenUse tokens = tab.Lines().TokensOf("");
        Json each = {{"session", tab.Session()}, {"title", about["title"]}, {"account", tab.GoesOnWith().name}, {"model", tab.ModelInUse().empty() ? tab.Model() : tab.ModelInUse()}, {"state", state},
                     {"active", about.value("active", false)}, {"since", now.time}, {"tokens", {{"input", tokens.input}, {"cache", tokens.cache}, {"output", tokens.output}}}, {"context", static_cast<int64_t>(tab.Context().used)},
                     {"agents", Json::array()}};
        for (const RunningAgent& agent : tab.Lines().Agents()) {
            const ChatEntry* entry = tab.Lines().FindTool(agent.tool);
            each["agents"].push_back({{"task", agent.name}, {"model", entry ? TextOf(entry->tool.input, "model") : ""}, {"since", agent.started}});
        }
        if (const ChatEntry* answer = tab.IsWorking() ? nullptr : LastAnswer(tab)) each["answer"] = Start(answer->text, kAnswerInReport);
        if (!tab.Questions().empty()) each["question"] = DescribeQuestion(app, tab, kLongestDetail);
        // For the bots: what the person stopped is no failure, and an agent of the editor has a conversation that waits for it.
        if (!tab.IsWorking() && tab.WasStopped()) each["wasStopped"] = true;
        if (!tab.IsWorking() && HasFailed(tab)) each["hasFailed"] = true;
        if (IsOfBot(tab)) each["isOfBot"] = true;
        if (tab.own) each["isAgent"] = true;
        conversations.push_back(std::move(each));
    }
    m_since = std::move(since);
    // For the talk of the assistant. The folder is as the person gave it: empty is the login that Claude Code uses by itself.
    Json accounts = Json::array();
    const std::string talker = GetSettings().Text("assistant.account"), model = GetSettings().Text("assistant.model");
    for (const auto& each : app.chat.shared.accounts.All()) {
        if (!each->service.empty() || each->isTakenOut || each->state == Account::State::Out) continue;
        const bool isUsed = each.get() == app.chat.shared.accounts.OfClaude();
        // The talk has no window that reads how much it uses.
        if (each->ceiling < kNoCeiling && GetSettings().On("assistant.enabled") && (talker.empty() ? isUsed : each->name == talker)) app.chat.shared.accounts.Freshen(*each);
        accounts.push_back({{"name", each->name}, {"folder", PathText(each->folder)}, {"isUsed", isUsed}, {"held", HeldText(*each, model)}});
    }
    return {{"folder", PathText(app.folder)}, {"project", app.ProjectName()}, {"process", OwnId()}, {"inFront", app.host.IsInUse()}, {"conversations", std::move(conversations)}, {"accounts", std::move(accounts)}};
}

std::vector<RemoteOperation> HostOperations() {
    return {
        {"answer_question", "The person answered the open question of a conversation outside of this window.", R"({"session": {"type": "string"}, "id": {"type": "string"}, "choice": {"type": "integer"}})", {"session", "id", "choice"},
         RemoteEffect::Changes, AnswerQuestion, true},
        {"last_answer", "The end of the last answer of a conversation.", R"({"session": {"type": "string"}, "letters": {"type": "integer"}})", {}, RemoteEffect::Reads, GiveLastAnswer, true},
        {"come_forward", "Brings this window to the front, with the conversation.", R"({"session": {"type": "string"}})", {}, RemoteEffect::Reads, ComeForward, true},
        {"take_order", "What the person said to the assistant for a conversation, word for word.",
         R"({"session": {"type": "string"}, "sentences": {"type": "array", "items": {"type": "object"}}, "note": {"type": "string"}, "isConfirmed": {"type": "boolean"}, "isByVoice": {"type": "boolean"}, "isFromPhone": {"type": "boolean"}, "pictures": {"type": "array", "items": {"type": "string"}}})", {"sentences", "isConfirmed"}, RemoteEffect::Changes, TakeOrder, true},
        {"service_press", "If this is the number of the button that the person just pressed to bring keys, to let programs ask, to name a script, to limit a week, to change the team, to connect a phone or to change a bot. It counts once.", R"({"press": {"type": "string"}})", {"press"}, RemoteEffect::Reads, TakePress, true},
    };
}

} // namespace next
