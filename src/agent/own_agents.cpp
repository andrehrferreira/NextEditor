#include "agent/own_agents.h"
#include "agent/background_tasks.h"
#include "agent/conversation.h"
#include "agent/relay.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "platform/host.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <ranges>
#include <stdexcept>

namespace next {
namespace {

using State = OwnAgent::State;

constexpr const char* kStates[] = {"waits", "works", "done", "failed", "stopped"};
constexpr const char* kPlan = "plan";
/// Who speaks to an agent. The title of that conversation tells it nothing.
constexpr const char* kStarter = "Main conversation";
constexpr size_t kLettersOfId = 8;
/// Letters of a report that go to the parent by themselves, and those that are kept for agent_status.
constexpr size_t kLongestReport = 6000, kLongestKept = 24000;
constexpr int kMostTries = 3;
/// Seconds before a request is sent again, for each time that it was.
constexpr double kBetweenTries = 3;
/// Claude Code begins a turn by itself a moment after something in the background ended.
constexpr double kSettles = 3;
/// Agents that are over and told, which each parent keeps. The oldest go first.
constexpr size_t kMostOver = 20;

const char* NameOf(State state) { return kStates[static_cast<size_t>(state)]; }
std::string ShortId(const Conversation& agent) { return agent.Id().substr(0, kLettersOfId); }

/// Not in the middle of a letter.
std::string Beginning(const std::string& text, size_t longest) {
    if (text.size() <= longest) return text;
    size_t end = longest;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return text.substr(0, end);
}

std::vector<Conversation*> AgentsOf(const App& app, const Conversation& parent) {
    std::vector<Conversation*> agents;
    for (const auto& tab : app.chat.Tabs())
        if (tab->own && tab->own->parent == parent.Id()) agents.push_back(tab.get());
    return agents;
}

Conversation* FindById(App& app, const std::string& id) {
    const auto found = std::ranges::find_if(app.chat.Tabs(), [&](const auto& tab) { return tab->Id() == id; });
    return found == app.chat.Tabs().end() ? nullptr : found->get();
}

Conversation& AgentOf(App& app, const Conversation& parent, const std::string& id) {
    for (Conversation* agent : AgentsOf(app, parent))
        if (id.size() >= kLettersOfId && agent->Id().starts_with(id)) return *agent;
    throw std::runtime_error("This conversation has no agent " + id + ". agent_status without an id lists them");
}

// ─── What it runs with ──────────────────────────────────────────────────────

/// How much a mode does without a question. One that is not known counts as the usual one.
int RankOf(const std::string& mode) {
    if (NeverAsks(mode)) return 4;
    constexpr std::string_view kOrder[] = {kPlan, "default", "acceptEdits", "auto"};
    const auto found = std::ranges::find(kOrder, mode);
    return found == std::end(kOrder) ? 1 : static_cast<int>(found - kOrder);
}

/// The most that an agent may do: what its parent may now.
std::string CeilingOf(const Conversation& agent, const Conversation& parent) {
    if (agent.own->readsOnly) return kPlan;
    const std::string& mode = parent.Mode();
    if (mode == "auto" && agent.HasOtherModel() && !parent.HasOtherModel()) return "acceptEdits"; // Claude Code has its Auto only for some models
    const bool isKnown = agent.ProviderId() == parent.ProviderId() || mode == kPlan || mode == "acceptEdits" || mode == "auto" || mode == "bypassPermissions";
    return isKnown && !mode.empty() ? mode : "default";
}

/// It never does more than its parent, also when the parent becomes stricter or somebody changed the mode of the agent.
void FollowMode(Conversation& agent, const Conversation& parent) {
    OwnAgent& own = *agent.own;
    const std::string ceiling = CeilingOf(agent, parent), seen = agent.Mode() + ">" + ceiling;
    if (seen == own.seenMode) return;
    if (agent.Mode() != ceiling && RankOf(agent.Mode()) >= RankOf(ceiling)) agent.SetMode(ceiling);
    own.seenMode = agent.Mode() + ">" + ceiling;
}

/// The entry of `agent.other-models` that allows it, which can be a whole maker.
bool IsAllowed(const std::string& provider, const std::string& model) {
    const std::string whole = std::format("{}/{}", provider, model), all = GetSettings().Text("agent.other-models");
    for (const auto part : all | std::views::split(',')) {
        std::string_view entry(part.begin(), part.end());
        while (!entry.empty() && entry.front() == ' ') entry.remove_prefix(1);
        while (!entry.empty() && entry.back() == ' ') entry.remove_suffix(1);
        if (!entry.empty() && (entry == provider || entry == whole)) return true;
    }
    return false;
}

struct Choice {
    /// Of ProviderSpec.
    std::string provider;
    /// Of Claude Code, null for the other makers.
    const Account* account = nullptr;
    std::string model;
    bool isOfParent = false;
};

std::string ServiceOf(const Conversation& chat) { return chat.ProviderId() == "claude" ? chat.GoesOnWith().service : ""; }
std::string ModelOf(const Conversation& chat) { return chat.HasOtherModel() ? chat.ModelOfOthers() : chat.Model().empty() ? chat.ModelInUse() : chat.Model(); }

Choice ChoiceOf(App& app, const Conversation& parent, const std::string& wish) {
    const AgentShared& shared = app.chat.shared;
    const std::string maker = parent.HasOtherModel() ? ServiceOf(parent) : parent.ProviderId();
    Choice choice{parent.ProviderId(), parent.ProviderId() == "claude" ? &parent.GoesOnWith() : nullptr, parent.HasOtherModel() ? parent.ModelOfOthers() : parent.Model(), true};
    if (wish.empty() || wish == ModelOf(parent) || wish == maker || wish == maker + "/" + ModelOf(parent)) return choice;
    // A model of OpenRouter has a "/" of its own, so the first part counts only when it is a maker.
    const std::string first = wish.substr(0, wish.find('/'));
    const auto service = std::ranges::find_if(shared.accounts.All(), [&](const auto& account) { return !account->service.empty() && account->service == first; });
    const bool isClaude = first == "claude", isService = service != shared.accounts.All().end(), isOther = !isClaude && !isService && shared.FindProvider(first);
    const std::string provider = isClaude || isService || isOther ? first : maker;
    choice.model = provider != first ? wish : wish.contains('/') ? wish.substr(first.size() + 1) : "";
    if (!IsAllowed(provider, choice.model))
        throw std::runtime_error(std::format("The person did not allow agents with {}. Leave the model out to use yours, or ask the person to add \"{}{}{}\" to \"Other models for agents\" in Settings", wish, provider, choice.model.empty() ? "" : "/", choice.model));
    choice.isOfParent = false;
    if (isClaude) choice.provider = "claude", choice.account = shared.accounts.OfClaude();
    else if (isService) choice.provider = "claude", choice.account = service->get();
    else if (isOther) choice.provider = first, choice.account = nullptr;
    if (choice.provider == "claude" ? !choice.account || shared.program.empty() : !shared.FindProvider(choice.provider) || shared.FindProvider(choice.provider)->program.empty())
        throw std::runtime_error("There is no program or login for " + wish + " on this computer");
    return choice;
}

void Use(Conversation& agent, const Choice& choice) {
    agent.SetProvider(choice.provider);
    if (choice.account) agent.UseAccount(*choice.account);
    if (!choice.account || !agent.HasOtherModel()) return agent.SetModel(choice.model);
    agent.SetModel("");
    agent.UseModelOfOthers(choice.model.empty() ? choice.account->model : choice.model);
}

// ─── Its life ───────────────────────────────────────────────────────────────

void End(Conversation& agent, State state, const std::string& report) {
    OwnAgent& own = *agent.own;
    own.state = state, own.report = Beginning(report, kLongestKept), own.ended = Now(), own.next.clear();
    if (own.report.size() < report.size()) own.report += "\n(It was longer, and the rest is not kept.)";
    own.isDelivered = false, own.quietSince = 0;
    agent.EndWork(); // its program costs memory, and a message starts another one
}

/// What it said after its last tool, or else the last thing that it said.
std::string ReportOf(const Conversation& agent) {
    std::string text;
    for (const ChatEntry& entry : agent.Lines().Entries() | std::views::reverse) {
        if (entry.kind == ChatEntry::Kind::Person || entry.kind == ChatEntry::Kind::Relayed || (entry.kind == ChatEntry::Kind::Tool && !text.empty())) break;
        if (entry.kind == ChatEntry::Kind::Text && !entry.text.empty()) text.insert(0, entry.text + (text.empty() ? "" : "\n\n"));
    }
    return text;
}

std::string ProblemOf(const Conversation& agent) {
    const auto& entries = agent.Lines().Entries();
    const auto last = std::ranges::find(entries | std::views::reverse, ChatEntry::Kind::Problem, &ChatEntry::kind);
    return last == entries.rend() ? "" : last->text;
}

void Begin(App& app, Conversation& agent, const Conversation& parent) {
    OwnAgent& own = *agent.own;
    own.state = State::Works, own.isDelivered = false, own.tries = 0, own.begun = Now(), own.ended = 0;
    FollowMode(agent, parent);
    const std::string rule = own.readsOnly ? " Change nothing: only read and report." : "";
    agent.RelayFramed(app, kStarter, OwnAgentText(kFromParent, kStarter, "Do it alone, and end with your report: your last text goes back to it." + rule, own.next), false);
    app.chat.shared.hasChanged = true;
}

bool IsQuiet(const Conversation& agent) {
    return !agent.IsWorking() && !agent.IsReading() && !agent.IsLoading() && !agent.WillGoOn() && !agent.WaitsForModel() && !agent.WillLeave() && !agent.IsAtLimit() && agent.Questions().empty() && agent.Queue().empty() &&
           agent.CountRelayed() == 0 && agent.Lines().Agents().empty() && agent.Lines().Background().Working() == 0;
}

/// Sees if it is over, or if its last request goes once more.
void Look(App& app, Conversation& agent) {
    OwnAgent& own = *agent.own;
    if (!IsQuiet(agent)) return void(own.quietSince = 0);
    const double now = ImGui::GetTime();
    if (own.quietSince == 0) own.quietSince = now;
    if (agent.WasStopped()) return End(agent, State::Stopped, ReportOf(agent));
    const bool hasFailed = agent.CanContinue() || agent.HasEndedBadly();
    const double wait = hasFailed ? kBetweenTries * (own.tries + 1) : agent.ProviderId() == "claude" ? kSettles : 0;
    if (const double left = own.quietSince + wait - now; left > 0) return app.host.WakeIn(left);
    if (!hasFailed) return End(agent, State::Done, ReportOf(agent));
    if (own.tries >= kMostTries || !agent.CanContinue()) {
        const std::string said = ReportOf(agent), why = ProblemOf(agent);
        return End(agent, State::Failed, why + (why.empty() || said.empty() ? "" : "\n\nThe last thing that it said:\n") + said);
    }
    ++own.tries, own.quietSince = 0;
    agent.Continue(app);
}

std::string StateText(const Conversation& agent) {
    const OwnAgent& own = *agent.own;
    const std::string id = " Its id is " + ShortId(agent) + ".";
    if (own.state == State::Failed) return "It failed." + id;
    if (own.state == State::Stopped) return "It was stopped before its end." + id;
    return "It is done." + id;
}

std::string TextFor(const Conversation& agent) {
    const OwnAgent& own = *agent.own;
    std::string text = own.report.empty() ? "(It said nothing.)" : Beginning(own.report, kLongestReport);
    if (own.report.size() > text.size() && !own.report.empty()) text += "\n(It is longer. agent_status with this id gives all of it.)";
    return OwnAgentText(kFromOwnAgent, own.name, StateText(agent), text);
}

void Deliver(App& app, Conversation& agent, Conversation& parent) {
    OwnAgent& own = *agent.own;
    if (own.isDelivered || !own.IsOver() || own.state == State::Stopped) return; // one that was stopped wakes nobody
    // These read nothing in the middle of a turn, and in it they can still ask for the report themselves.
    if (parent.ProviderId() != "claude" && parent.IsWorking()) return;
    own.isDelivered = true;
    // Each message is a turn of the parent. So a report waits a little when more of them can come, and the last one brings them all.
    const bool areMore = std::ranges::any_of(AgentsOf(app, parent), [](const Conversation* each) { return !each->own->IsOver(); });
    parent.RelayFramed(app, own.name, TextFor(agent), areMore);
    app.chat.shared.hasChanged = true;
}

/// What it does now, in the words of the rows.
std::string DoingNow(const App& app, const Conversation& agent) {
    if (agent.own->state == State::Waits) return "In the queue";
    if (!agent.Questions().empty()) return "Waits for your answer";
    if (agent.IsAtLimit()) return "Waits for the end of the limit";
    bool hasText = false;
    for (const ChatEntry& entry : agent.Lines().Entries() | std::views::reverse) {
        if (entry.kind == ChatEntry::Kind::Person || entry.kind == ChatEntry::Kind::Relayed) break;
        hasText = hasText || entry.kind == ChatEntry::Kind::Text;
        if (entry.kind != ChatEntry::Kind::Tool) continue;
        const ToolLook look = LookOf(app, entry.tool, entry.tool.input);
        return look.what.empty() ? look.name : look.name + "  " + look.what;
    }
    return hasText ? "Writing" : "";
}

OwnRow RowOf(const App& app, Conversation& agent) {
    const OwnAgent& own = *agent.own;
    OwnRow row{&agent, {}, own.IsOver()};
    RunningAgent& shown = row.shown.agent;
    shown.task = agent.Id(), shown.name = own.name, shown.started = own.begun, shown.doing = DoingNow(app, agent);
    shown.isWaiting = own.state == State::Waits || !agent.Questions().empty() || agent.IsAtLimit();
    shown.moved = agent.LastSign() > 0 ? agent.LastSign() : TaskClock();
    row.shown.end = own.state == State::Failed ? EndedAgent::End::Failed : own.state == State::Stopped ? EndedAgent::End::Stopped : EndedAgent::End::Done;
    row.shown.time = own.ended;
    return row;
}

Json Told(const Conversation& agent) {
    const OwnAgent& own = *agent.own;
    Json told = {{"id", ShortId(agent)}, {"name", own.name}, {"state", NameOf(own.state)}};
    if (own.state == State::Works && !agent.Questions().empty()) told["waits_for"] = "an answer of the person";
    if (own.state == State::Works && agent.IsAtLimit()) told["waits_for"] = "the end of the limit of its plan";
    if (own.state == State::Works && agent.LastSign() > 0) told["seconds_since_last_sign"] = std::max<int64_t>(0, TaskClock() - agent.LastSign());
    if (const int64_t size = std::max(agent.Size(), static_cast<int64_t>(agent.Context().used)); size > 0) told["context_tokens"] = size; // Kimi tells only the second
    return told;
}

} // namespace

Json OwnAgent::Saved() const {
    Json saved = {{"parent", parent}, {"name", name}, {"state", NameOf(state)}, {"begun", begun}, {"ended", ended}};
    if (!next.empty()) saved["next"] = next;
    if (readsOnly) saved["readsOnly"] = true;
    if (isDelivered) saved["delivered"] = true;
    if (!report.empty()) saved["report"] = report;
    return saved;
}

void OwnAgent::LeaveHere(const std::string& said) {
    if (IsOver()) return;
    state = State::Stopped, report = said, ended = Now(), next.clear(), isDelivered = false;
}

OwnAgent OwnAgent::From(const Json& saved) {
    OwnAgent own;
    own.parent = TextOf(saved, "parent"), own.name = TextOf(saved, "name"), own.next = TextOf(saved, "next"), own.report = TextOf(saved, "report");
    const auto state = std::ranges::find(kStates, TextOf(saved, "state"));
    own.state = state == std::end(kStates) ? State::Stopped : static_cast<State>(state - kStates);
    own.readsOnly = FlagOf(saved, "readsOnly"), own.isDelivered = FlagOf(saved, "delivered");
    own.begun = static_cast<int64_t>(NumberOf(saved, "begun")), own.ended = static_cast<int64_t>(NumberOf(saved, "ended"));
    return own;
}

bool OwnAgents::AreFor(const Conversation& chat) {
    return !chat.own && !chat.IsHelper() && (chat.ProviderId() == "kimi" || chat.ProviderId() == "grok" || chat.HasOtherModel());
}

Conversation& OwnAgents::ParentOf(App& app, const std::string& id) {
    Conversation* parent = id.empty() ? nullptr : FindById(app, id);
    if (!parent) throw std::runtime_error("Only a conversation of this window starts agents, with its own tool and not with a script");
    if (parent->own) throw std::runtime_error("An agent starts no agents. Do it yourself, or say in your report what is left");
    if (!AreFor(*parent)) throw std::runtime_error("This conversation has agents of its own. Use those");
    return *parent;
}

Json OwnAgents::Start(App& app, Conversation& parent, const Order& order) {
    if (order.task.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error("The agent needs a task. It knows nothing of this conversation, so say all that it needs");
    if (!app.chat.shared.isTrusted(parent.Folder())) throw std::runtime_error("An agent starts only in a folder that the person trusts. Ask the person to answer the question about it in the editor");
    const Choice choice = ChoiceOf(app, parent, order.model);
    if (order.readsOnly && choice.provider != "claude")
        if (const auto modes = app.chat.shared.ModesOf(choice.provider); !modes.empty() && !std::ranges::contains(modes, kPlan, &ProviderModeInfo::id))
            throw std::runtime_error("This model has no mode that only reads. Start it without read_only");
    std::vector<const Conversation*> over;
    for (const Conversation* agent : AgentsOf(app, parent))
        if (agent->own->IsOver() && agent->own->isDelivered && !app.chat.IsSeen(*agent)) over.push_back(agent);
    if (over.size() >= kMostOver) app.chat.Close(**std::ranges::min_element(over, {}, [](const Conversation* agent) { return agent->own->ended; }));

    Conversation& agent = app.chat.AddQuiet();
    const std::string name = NameFromOutside(order.name.empty() ? Beginning(order.task, 40) : order.name);
    OwnAgent& own = agent.own.emplace();
    own.parent = parent.Id(), own.name = name, own.next = order.task, own.readsOnly = order.readsOnly, own.begun = Now();
    Use(agent, choice);
    agent.SetEffort(choice.isOfParent ? parent.Effort() : "");
    agent.SetMode(CeilingOf(agent, parent));
    agent.Rename(name); // no title is made for it, which costs a request
    app.chat.shared.hasChanged = true;
    app.host.Wake();
    Json told = Told(agent);
    told["note"] = "The report comes as a message by itself. Go on with what does not need it, or end your turn: do not wait with a command";
    return told;
}

Json OwnAgents::Status(App& app, Conversation& parent, const std::string& id) {
    if (!id.empty()) {
        Conversation& agent = AgentOf(app, parent, id);
        Json told = Told(agent);
        if (!agent.own->IsOver()) {
            if (const std::string last = agent.LastLine(); !last.empty()) told["last"] = last;
            return told;
        }
        told["report"] = agent.own->report;
        told["about_the_report"] = "It is from the agent and not from the person";
        agent.own->isDelivered = true, app.chat.shared.hasChanged = true;
        parent.DropRelayed(TextFor(agent)); // it can still wait for those of the others, and would be read twice
        return told;
    }
    Json list = Json::array();
    for (const Conversation* agent : AgentsOf(app, parent)) list.push_back(Told(*agent));
    return {{"agents", std::move(list)}};
}

Json OwnAgents::Tell(App& app, const Conversation& parent, const std::string& id, const std::string& text) {
    Conversation& agent = AgentOf(app, parent, id);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error("There is no text");
    OwnAgent& own = *agent.own;
    if (own.state == State::Works) {
        agent.RelayFramed(app, kStarter, OwnAgentText(kFromParent, kStarter, "It belongs to the task that you do now.", text), false);
    } else { // its turn comes again
        own.next += (own.next.empty() ? "" : "\n\n") + text;
        own.state = State::Waits, own.isDelivered = false;
    }
    app.chat.shared.hasChanged = true;
    app.host.Wake();
    return Told(agent);
}

Json OwnAgents::Stop(App& app, const Conversation& parent, const std::string& id) {
    std::vector<Conversation*> agents = id.empty() ? AgentsOf(app, parent) : std::vector{&AgentOf(app, parent, id)};
    Json list = Json::array();
    for (Conversation* agent : agents) {
        if (agent->own->IsOver()) {
            if (!id.empty()) list.push_back(Told(*agent));
            continue;
        }
        End(*agent, State::Stopped, ReportOf(*agent));
        agent->own->isDelivered = true; // who stopped it knows
        list.push_back(Told(*agent));
    }
    return {{"agents", std::move(list)}};
}

void OwnAgents::StopHere(Conversation& agent) {
    if (!agent.own->IsOver()) End(agent, State::Stopped, ReportOf(agent));
}

std::vector<OwnRow> OwnAgents::RowsOf(const App& app, const Conversation& parent, int64_t endedFor) {
    std::vector<OwnRow> rows, over;
    for (Conversation* agent : AgentsOf(app, parent))
        if (!agent->own->IsOver()) rows.push_back(RowOf(app, *agent));
        else if (Now() - agent->own->ended < endedFor) over.push_back(RowOf(app, *agent));
    std::ranges::stable_sort(over, std::ranges::greater{}, [](const OwnRow& row) { return row.shown.time; });
    std::ranges::move(over, std::back_inserter(rows));
    return rows;
}

std::vector<Conversation*> OwnAgents::AskingOf(const App& app, const Conversation& parent) {
    std::vector<Conversation*> asking = AgentsOf(app, parent);
    std::erase_if(asking, [](const Conversation* agent) { return agent->Questions().empty(); });
    std::ranges::stable_sort(asking, {}, [](const Conversation* agent) { return agent->own->asksSince > 0 ? agent->own->asksSince : FLT_MAX; }); // one of this frame has no time yet
    return asking;
}

void OwnAgents::Update(App& app) {
    const auto& tabs = app.chat.Tabs();
    const auto most = static_cast<std::ptrdiff_t>(std::clamp(GetSettings().Number("agent.most-agents"), 1.0f, 8.0f));
    auto working = std::ranges::count_if(tabs, [](const auto& tab) { return tab->own && tab->own->state == State::Works; });
    for (size_t i = 0; i < tabs.size(); ++i) { // a message to a parent adds no tab, but it is not worth the risk
        Conversation& agent = *tabs[i];
        if (!agent.own) continue;
        Conversation* parent = FindById(app, agent.own->parent);
        if (!parent) continue; // it takes its agents along when it closes
        OwnAgent& own = *agent.own;
        if (own.state == State::Works && !agent.Session().empty()) own.next.clear(); // from here on the session has it
        FollowMode(agent, *parent);
        if (agent.Questions().empty()) own.asksSince = 0;
        else if (own.asksSince == 0) own.asksSince = ImGui::GetTime();
        if (own.state == State::Works && own.readsOnly && agent.Mode() != kPlan) // its maker did not take the mode, and nothing else would hold it back
            End(agent, State::Failed, std::format("Its model did not go to the mode that only reads, but to \"{}\", so it was ended before it could change something. Start it without read_only, or do it yourself.", agent.Mode()));
        if (own.IsOver() && agent.IsWorking() && !agent.IsEnding()) own.state = State::Works, own.isDelivered = false, own.tries = 0, ++working; // the person wrote to it
        if (own.state == State::Waits && working < most) Begin(app, agent, *parent), ++working;
        else if (own.state == State::Works) Look(app, agent);
        Deliver(app, agent, *parent);
    }
}

Json OwnAgents::RulesFor(const Json& rules) {
    Json kept = Json::array();
    for (const Json& rule : rules)
        if (TextOf(rule, "type") != "setMode") kept.push_back(rule);
    return kept;
}

void OwnAgents::Follow(App& app, Conversation& agent) {
    if (const Conversation* parent = FindById(app, agent.own->parent)) FollowMode(agent, *parent);
}

bool OwnAgents::OnlyPlans(App& app, const Conversation& agent) {
    const Conversation* parent = FindById(app, agent.own->parent);
    return agent.own->readsOnly || !parent || CeilingOf(agent, *parent) == kPlan;
}

bool OwnAgents::AreAtWork(App& app, const Conversation& parent) {
    return std::ranges::any_of(AgentsOf(app, parent), [](const Conversation* agent) { return !agent->own->IsOver() || (!agent->own->isDelivered && agent->own->state != State::Stopped); });
}

std::string OwnAgents::TakeStopped(App& app, const Conversation& parent) {
    std::string text;
    for (Conversation* agent : AgentsOf(app, parent)) {
        if (agent->own->state != State::Stopped || agent->own->isDelivered) continue;
        agent->own->isDelivered = true;
        text += (text.empty() ? "" : "\n") + TextFor(*agent);
    }
    return text;
}

} // namespace next
