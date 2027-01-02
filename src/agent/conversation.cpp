#include "agent/conversation.h"
#include "agent/conversation_parts.h"
#include "agent/mentions.h"
#include "agent/relay.h"
#include "agent/shared_memory.h"
#include "app/app.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/host.h"
#include "remote/keepers.h"
#include "settings/settings.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>
#include <ranges>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

/// A conversation that somebody else wrote to since then may still be open there. Two writers would ruin its file.
constexpr auto kOthersWork = std::chrono::minutes(2);
/// After this long without stopping, the person is told that only the end of its process stops it.
constexpr double kStopsWithin = 6;
constexpr int kLongestHook = 10;

bool IsFresh(const std::filesystem::path& file) {
    std::error_code problem;
    const auto written = std::filesystem::last_write_time(file, problem);
    return !problem && std::filesystem::file_time_type::clock::now() - written < kOthersWork;
}

ModelChoice ModelFrom(const Json& json) {
    ModelChoice model{TextOf(json, "value"), TextOf(json, "displayName"), TextOf(json, "description"), {}, FlagOf(json, "supportsAutoMode")};
    for (const Json& effort : PartOf(json, "supportedEffortLevels"))
        if (effort.is_string()) model.efforts.push_back(effort.get<std::string>());
    return model;
}

std::string WhyLinkEnded(const AgentLink& link, std::string_view name) {
    if (!link.LastWords().empty()) return link.LastWords();
    if (link.ExitCode() == kNoRoomForAgent) return std::format("{} did not start: the agents of all the windows have as many programs open as they may. Settings > Agent has the limit", name);
    return std::format("{} ended with code {}", name, link.ExitCode());
}

} // namespace

// ─── What it is ─────────────────────────────────────────────────────────────

bool Conversation::IsAtRest() const { return !m_isWorking && !m_isBlocked && m_questions.empty() && m_queue.empty() && m_timeline.Agents().empty() && m_timeline.Background().Working() == 0; }

void Conversation::Rename(const std::string& title) {
    m_title = title, m_isNamed = true;
    if (m_link && m_link->IsRunning() && m_providerId == "claude") m_link->AskControl({{"subtype", "rename_session"}, {"title", title}});
    Changed();
}

std::string Conversation::Prompt() const {
    const auto first = std::ranges::find(m_timeline.Entries(), Kind::Person, &ChatEntry::kind);
    return first == m_timeline.Entries().end() ? m_title : first->text;
}

bool Conversation::IsProcessOfOthers() const {
    const Account* account = m_shared.accounts.Find(m_processAccount);
    return account && !account->service.empty();
}

double Conversation::WorkingSeconds() const { return IsWorking() || IsAwaited() ? ImGui::GetTime() - m_workingSince : 0; }

// ─── The process ────────────────────────────────────────────────────────────

std::filesystem::path Conversation::NotesFor(App& app, const Account& account) const {
    const Accounts& accounts = m_shared.accounts;
    if (!GetSettings().On("agent.share-memory") || m_shared.store.empty() || HasOwnNotes(accounts.FolderOf(account), m_folder)) return {};
    std::vector<NotesOwner> owners;
    for (const auto& each : accounts.All())
        if (each->service.empty()) owners.push_back({each->name, accounts.FolderOf(*each)});
    const SharedNotes shared = ShareNotes(m_shared.store, owners, m_folder);
    if (shared.taken) app.Log(LogLevel::Info, "Agent", std::format("{} notes of Claude about this project came along for all accounts", shared.taken));
    if (!shared.problem.empty()) app.Log(LogLevel::Warning, "Agent", shared.problem);
    return shared.folder;
}

std::optional<KeeperPlace> Conversation::KeeperFor(App& app, const Account& account) const {
    // The way to the models of others goes through this window, so a process with one ends with it.
    if (!account.service.empty()) return {};
    std::optional<KeeperPlace> place = PlaceOfKeepers(m_shared.store, m_shared.keepersOwner, m_shared.keepersIdle);
    if (!place || !place->keeper.empty()) return place;
    app.Log(LogLevel::Warning, "Agent", "The program that keeps Claude Code could not be copied, so this one ends with the window");
    return {};
}

bool Conversation::Start(App& app) {
    const bool usesOtherAccount = m_providerId != "claude" && !m_isWorking && m_processHome != m_shared.providerAccounts.ActiveFolder(m_providerId);
    // The project got its steps after this process began, which has no tool to hand one in.
    const bool learnsSteps = m_link && !m_handsIn && !m_isWorking && !m_timeline.HasAgentAtWork() && m_timeline.Background().Working() == 0 && app.supervisor.Applies(app, *this);
    if (m_link && m_link->IsRunning() && !usesOtherAccount && !learnsSteps && (m_isWorking || !m_link->Kept() || m_link->Kept()->TakesInput())) return true;
    // One that was without a window for too long takes nothing more. Its conversation goes on in another one.
    if (m_link && !m_isWorking && m_link->Kept() && !m_link->Kept()->TakesInput()) CloseProcess();
    if (m_link && (usesOtherAccount || learnsSteps)) CloseProcess(); // the person chose another one, and this process would go on with the one of before
    const Settings& settings = GetSettings();
    const ProviderSpec* spec = m_shared.FindProvider(m_providerId);
    const AgentProtocol protocol = spec ? spec->protocol : (m_providerId == "claude" ? AgentProtocol::Claude : AgentProtocol::Acp);

    LinkStart start;
    start.providerId = m_providerId;
    start.folder = m_folder;
    start.server = app.ProgramFile("python/nexteditor_mcp.py");
    start.model = m_model;
    start.effort = m_effort;
    start.mode = m_mode;
    start.canBypass = m_canBypass = settings.On("agent.bypass");
    start.suggests = settings.On("agent.suggestions") && !own;
    if (OwnAgents::AreFor(*this)) start.conversation = m_id;
    start.isAgent = own.has_value();

    if (protocol == AgentProtocol::Claude) {
        const Account& account = GoesOnWith();
        start.program = spec && !spec->program.empty() ? spec->program : m_shared.program;
        start.account = account.folder;
        start.savesTokens = settings.On("agent.save-tokens"), start.hasHourCache = settings.On("agent.hour-cache");
        start.compactAt = CompactAt(), start.longestOutput = static_cast<int>(settings.Number("agent.longest-output") * 1000);
        if (!account.service.empty()) {
            ModelService& others = m_shared.others;
            // A router that did not answer a moment ago may be back, so only its key is looked at. Without it the address says so.
            const bool isRouter = account.service == kRouterAccount;
            isRouter ? others.LookAtRouter() : others.Want();
            const std::string why = !others.Problem().empty() ? others.Problem() : !others.IsReady() || others.IsStarting(account.service) ? "The way to the model did not open yet. Try again in a moment"
                                    : others.HasKey(account.service) ? ""
                                    : isRouter ? "Your router has no key here yet. Type it in the page AI Services, at Local router" : "There is no key of OpenRouter yet. Type it in the page AI Services";
            if (!why.empty()) return m_timeline.Add(Kind::Problem, why), false;
            m_otherModel = ModelOfOthers(), start.model = others.SpelledName(m_otherModel), start.effort.clear(), start.hasHourCache = false;
            // Claude Code does not know how much such a model takes, and it would go on writing until the model refuses.
            start.compactAt = CompactAt(others.SizeOf(m_otherModel));
            start.isWithoutAgents = true;
            start.variables = others.Join(m_line, account.service, m_otherModel);
            if (start.variables.empty()) return m_timeline.Add(Kind::Problem, "Windows gave no safe token, so nothing was sent"), false;
        } else {
            start.notes = NotesFor(app, account), start.modelTable = ModelTable();
        }
        const bool isWithAnother = FlagOf(m_elsewhere, "taken") || IsInAnotherWindow(m_elsewhere);
        // The first window is gone, and what it left goes on. Two processes would write the same conversation.
        // Its keeper is ended and not asked, because it can refuse this window.
        if (m_elsewhere.is_object() && !isWithAnother && !KeptProcess::EndRefused(TextOf(m_elsewhere, "id")))
            return m_timeline.Add(Kind::Problem, "The Claude Code that still works on this conversation could not be ended, so nothing was sent. Close the editor that started it, and try again"), false;
        const bool isElsewhere = !m_cut && !m_file.empty() && (isWithAnother || (!m_shared.written.contains(m_session) && IsFresh(m_file)));
        start.goesOn = !m_cut && !m_file.empty() && m_account == account.Id() && !isElsewhere;
        start.session = start.goesOn ? m_session : NewUuid();
        if (!start.goesOn && !(m_cut && m_cut->empty())) start.from = m_file, start.until = m_cut.value_or("");
        start.keeper = KeeperFor(app, account);
        start.handsIn = m_handsIn = app.supervisor.Applies(app, *this);
        m_link = MakeAgentLink(AgentProtocol::Claude);
        m_restLine = m_savedLine = 0, m_answered.clear();
        if (const std::string problem = m_link->Start(start); !problem.empty()) return m_link.reset(), m_timeline.Add(Kind::Problem, problem), false;
        m_elsewhere = nullptr, m_nextSession = start.session;
        m_nextFile = m_file.empty() ? m_file : NextFile(m_file, m_shared.accounts.FolderOf(account), m_nextSession);
        // Not to a fork or a copy: the first goes on by itself, and two would write to the same files.
        if (!start.from.empty() && !m_session.empty() && !isElsewhere) BringAgents(m_file, m_nextFile);
        if (isElsewhere) m_session.clear(), m_timeline.Add(Kind::Notice, isWithAnother ? "Another window has this conversation, so it goes on here as a copy" : "Another program wrote to this conversation a moment ago, so it goes on here as a copy");
        m_processAccount = account.Id(), m_modelOfProcess = account.service.empty() ? "" : m_otherModel;
        AskAbilities(app);
        app.Log(LogLevel::Info, "Agent", "Claude Code started with the account " + account.name);
        return true;
    }

    if (!m_shared.isTrusted(m_folder)) return m_timeline.Add(Kind::Problem, ProviderName() + " starts only in a folder that you trust. Answer the question about it here, and send the message again"), false;
    if (IsFree(m_mode) && !m_canBypass) start.mode = m_mode = "default";
    start.hasLines = std::ranges::contains(m_timeline.Entries(), Kind::Text, &ChatEntry::kind);
    start.program = spec ? spec->program : (m_providerId == "antigravity" ? m_shared.agyProgram : std::filesystem::path());
    if (spec) start.args = spec->args, start.envHomeVar = spec->envHomeVar;
    start.account = m_processHome = m_shared.providerAccounts.ActiveFolder(m_providerId);
    start.session = m_session;
    start.goesOn = !m_session.empty();
    start.handsIn = m_handsIn = app.supervisor.Applies(app, *this);
    start.given = m_given = m_shared.givenIn(m_folder), start.asker = m_id;

    m_link = MakeAgentLink(protocol);
    const std::string providerId = m_providerId;
    if (const std::string problem = m_link->Start(
            start,
            [this](const std::string& sessionId) {
                if (sessionId.empty()) return;
                if (!m_session.empty() && m_session != sessionId) m_timeline.Add(Kind::Notice, ProviderName() + " could not open its earlier session, so this is a new one: it does not know what was said above");
                m_session = m_nextSession = sessionId, Changed();
            },
            [this, providerId](const std::vector<ProviderModelInfo>& models, const std::vector<ProviderModeInfo>& modes, const std::string& currentModel, const std::string& currentMode) {
                if (!models.empty()) {
                    std::vector<ModelChoice> choices;
                    const std::vector<std::string> efforts = providerId == "antigravity" ? std::vector<std::string>{"low", "medium", "high", "xhigh"} : std::vector<std::string>{};
                    for (const ProviderModelInfo& each : models) choices.push_back({each.id, each.name, "", efforts, false});
                    m_shared.providerModels[providerId] = choices;
                    if (providerId == "antigravity") m_shared.agyModels = std::move(choices);
                }
                if (!modes.empty()) {
                    m_shared.providerModes[providerId] = modes;
                    if (providerId == "antigravity") m_shared.agyModes = modes;
                }
                if (!currentModel.empty() && m_modelInUse.empty()) m_modelInUse = currentModel;
                if (!currentMode.empty() && m_mode.empty()) m_mode = currentMode;
            });
        !problem.empty()) {
        m_link.reset();
        return m_timeline.Add(Kind::Problem, problem), false;
    }
    m_nextSession = m_session.empty() ? providerId + "-pending" : m_session;
    m_nextFile.clear(), m_processAccount.clear(), m_modelOfProcess.clear(); // those are of Claude Code
    m_isToldSilence = false;
    app.Log(LogLevel::Info, "Agent", ProviderName() + " started");
    return true;
}

void Conversation::AskAbilities(const App& app) {
    if (!m_link || m_providerId != "claude") return;
    std::string locked = "Bash|PowerShell";
    if (m_handsIn)
        for (const std::string& tool : app.supervisor.LockedTools()) locked += "|" + tool;
    const Json afterCommand = Json::array({{{"matcher", "Bash|PowerShell"}, {"hookCallbackIds", Json::array({kAfterCommand})}, {"timeout", kLongestHook}}});
    const Json hooks = {{"PreToolUse", Json::array({{{"matcher", "Read|Edit|MultiEdit|Write"}, {"hookCallbackIds", Json::array({kBeforeFile})}}, {{"matcher", locked}, {"hookCallbackIds", Json::array({kBeforeCommand})}, {"timeout", kLongestHook}}})}, {"PostToolUse", afterCommand}, {"PostToolUseFailure", afterCommand},
                        {"UserPromptSubmit", Json::array({{{"hookCallbackIds", Json::array({kBeforeMessage})}, {"timeout", kLongestHook}}})}, {"SubagentStart", Json::array({{{"hookCallbackIds", Json::array({kBeforeAgent})}, {"timeout", kLongestHook}}})}};
    m_link->AskControl({{"subtype", "initialize"}, {"hooks", hooks}}, [this](const Json& answer, const std::string&) {
        if (!PartOf(answer, "models").empty() && !IsProcessOfOthers()) { // there each name of Claude is a model of the other company
            m_shared.models.clear();
            for (const Json& each : PartOf(answer, "models")) m_shared.models.push_back(ModelFrom(each));
        }
        if (PartOf(answer, "commands").empty()) return;
        m_shared.commands.clear();
        for (const Json& each : PartOf(answer, "commands")) m_shared.commands.push_back({TextOf(each, "name"), TextOf(each, "description"), TextOf(each, "argumentHint")});
    });
}

void Conversation::KeepFile() {
    if (m_providerId != "claude") return;
    if (m_nextSession.empty() || (m_nextSession == m_session && !m_file.empty())) return;
    const Account* account = m_shared.accounts.Find(m_processAccount);
    const std::filesystem::path file = account ? FindConversation(m_shared.accounts.FolderOf(*account), m_nextSession) : std::filesystem::path();
    if (file.empty()) return;
    if (!m_session.empty() && m_session != m_nextSession) m_earlier.push_back(m_session);
    m_session = m_nextSession, m_account = m_processAccount, m_file = file;
    m_cut.reset();
    m_shared.written.insert(m_session);
    Changed();
}

void Conversation::CloseProcess() {
    if (m_briefing.IsWorking()) m_briefCancelled = true;
    if (m_providerId == "claude") KeepFile();
    if (!m_isTaken) std::ranges::move(std::exchange(m_toldAgents, {}), std::back_inserter(m_lostAgents));
    std::ranges::move(m_timeline.EndProcess(), std::back_inserter(m_lostAgents));
    if (m_link) m_link->End();
    m_link.reset();
    m_comesBack = false, m_back.clear();
    m_shared.others.Leave(m_line);
    m_nextSession.clear();
}

void Conversation::EndWork() {
    const bool wasWorking = m_isWorking;
    CloseProcess();
    EndTurn();
    m_questions.clear(), m_queue.clear(), m_relayed.clear(), m_relayedPictures.clear();
    if (wasWorking) m_open.clear(); // what failed at its end can be tried again by the person
    m_isToldToGoOn = m_goesOnAfterStart = false;
    Changed();
}

void Conversation::Update(App& app) {
    if (m_providerId != "claude" && IsFree(m_mode) && !GetSettings().On("agent.bypass")) SetMode("default"); // the person took the setting back
    if (std::optional<std::string> brief = m_briefing.Take()) {
        Queued msg = std::move(*std::exchange(m_briefPending, std::nullopt));
        if (std::exchange(m_briefCancelled, false)) {
            EndTurn();
            m_timeline.Add(Kind::Notice, "Interrupted");
        } else {
            m_hasBriefStart = true;
            const std::string titleText = msg.draft.IsEmpty() && !msg.relayed.empty() ? SentText(msg.relayed.front().second) : msg.draft.text;
            if (!brief->empty() && msg.content.is_array())
                msg.content.insert(msg.content.begin(), TextBlock("<system-reminder>" + *brief + "</system-reminder>"));
            Send(app, {std::move(msg)});
            TitleFrom(app, titleText);
        }
    }
    const bool isWanted = !own || !own->IsOver() || !m_relayed.empty() || app.chat.IsSeen(*this); // an agent that is over starts no program only to be there
    if (m_needsLoad && isWanted && m_shared.isTrusted(m_folder)) {
        m_needsLoad = false;
        CloseProcess();
        m_timeline.Clear();
        if (!Start(app) && m_goesOnAfterStart) WaitsToGoOn();
        m_isLoading = true;
    }
    if (std::optional<ReadConversation> read = m_reading.Take()) TakePast(*read);
    if (m_comesBack && !m_reading.IsWorking()) ComeBack(app);
    if (m_comesBack) return app.host.Wake();
    if (m_modelBy > 0 && !m_leaves && (m_queue.empty() || !HasToWaitForModel(app))) SendWaited(app);
    // Another maker tells what was said when it opens the conversation, and that comes before the message.
    if (m_goesOnAfterStart && !IsReading() && !IsModelStarting() && (m_providerId == "claude" || (!m_needsLoad && m_link && m_link->IsReady()))) {
        m_goesOnAfterStart = false;
        m_timeline.Add(Kind::Notice, "The editor started again. Going on from where it stopped");
        Send(app, {Queued{NewUuid(), Json::array({TextBlock(kAfterRestart)}), {}, false}});
        m_isToldToGoOn = true;
    }
    if (m_sendsDraft && !IsReading() && !WillGoOn() && (m_providerId == "claude" || !m_link || m_link->IsReady())) {
        m_sendsDraft = false;
        if (!draft.IsEmpty()) Say(app, std::exchange(draft, {}));
    }
    LeaveCeiling(app);
    for (const std::string& each : m_serverUses.TakeNews()) Relay(app, "supervisor", each);
    SendRelayed(app);
    KeepWorking(app);
    if (!m_nextSession.empty() && m_link) {
        const bool isAlive = m_link->IsRunning(); // asked before reading, so that the last lines are not lost
        for (const Json& message : m_link->Read()) m_isLoading = false, Take(app, message);
        if (!isAlive && (!m_link || !m_link->IsRunning()) && !m_nextSession.empty()) {
            const bool isStrange = (m_isWorking && !m_isInterrupted) || m_isLoading;
            const std::string words = m_link ? WhyLinkEnded(*m_link, ProviderName()) : ProviderName() + " ended";
            const KeptProcess* taken = m_link ? std::as_const(*m_link).Kept() : nullptr;
            Json keeper = taken && taken->IsTaken() ? PartOf(Saved(), "keeper") : Json();
            CloseProcess();
            EndTurn();
            if (keeper.is_object()) keeper["taken"] = true, m_elsewhere = std::move(keeper), m_timeline.Add(Kind::Notice, "Another window has this conversation now. What you write here goes on as a copy");
            else if (isStrange) m_timeline.Add(Kind::Problem, words), m_endedBadly = true;
            if (m_providerId != "claude" && m_goesOnAfterStart) WaitsToGoOn();
            // Its past did not come, and what goes out now begins a conversation that does not know it. Only somebody who asks for something does that.
            if (m_providerId != "claude" && !std::ranges::contains(m_timeline.Entries(), Kind::Text, &ChatEntry::kind)) m_work.StopHere();
        }
    }
    HoldAtCeiling(app);
    if (const KeptProcess* kept = m_link ? m_link->Kept() : nullptr; kept && IsAtRest()) m_restLine = kept->LastLine(), m_answered.clear();
    if (!m_file.empty()) {
        std::vector<AgentFiles::Work> agents;
        for (const RunningAgent& agent : m_timeline.Agents()) agents.push_back({agent.task, agent.tool});
        m_agentFiles.Update(m_file.parent_path() / PathFrom(m_session), agents, [&](const std::string& tool, const Json& message) { m_timeline.CountTokens(tool, message); });
    }
    for (const BackgroundTask& task : m_timeline.Background().Update(TaskClock())) { // for the person only, in the work, when Claude Code did not say it there
        const auto isSaid = [&](const ChatEntry& entry) { return entry.kind == Kind::Relayed && entry.text.contains("<task-id>" + task.id + "<"); };
        if (std::ranges::none_of(m_timeline.Entries(), isSaid)) m_timeline.Add(Kind::Relayed, EndText(task)).from = "Task";
    }
    if (m_rewinds) GiveBack(RewindTo(*std::exchange(m_rewinds, {})));
    if (m_stopBy > 0 && !m_isStuck && ImGui::GetTime() > m_stopBy) { // its agents would end with its process, so the person decides that
        m_isStuck = true;
        m_timeline.Add(Kind::Notice, "The agent did not stop yet. Press Esc again to end its process; its agents stop too");
    }
    if (!m_isWorking && !m_nextMode.empty()) SetMode(std::exchange(m_nextMode, {}));
    const bool isHeld = !m_queue.empty() && std::ranges::all_of(m_queue, &Queued::isHeld);
    if (m_leaves && !IsWorking() && !IsReading() && (m_isBlocked || !m_timeline.HasAgentAtWork()) && (m_queue.empty() || isHeld)) Leave(app);
    else if (!m_leaves && !IsWorking() && !WaitsForModel() && isHeld && !m_asksPerson && !m_isAtCeiling && !(m_isBlocked && m_providerId == "claude")) SendHeld(app);
    if (m_isAskingAgyServers) {
        const bool isAlive = m_agyServers.IsRunning();
        for (const std::string& line : m_agyServers.ReadLines()) m_agyServersBuffer += line + "\n";
        if (!isAlive && !m_agyServers.IsRunning()) {
            m_isAskingAgyServers = false;
            m_servers.clear();
            m_servers.push_back({"nexteditor", (m_link && m_link->IsRunning()) ? "connected" : "idle", "", "editor"});
            for (const AgyMcpServer& each : AgyLink::ParseServers(m_agyServersBuffer)) {
                const std::string state = each.status == "enabled" ? "connected" : each.status == "disabled" ? "disabled" : each.status;
                m_servers.push_back({each.name, state, "", "agy"});
            }
        }
    }
    if (m_isRunningAgyServerOp && !m_agyServerOp.IsRunning()) {
        m_isRunningAgyServerOp = false;
        if (!m_agyReconnectAfter.empty()) {
            const std::string name = std::exchange(m_agyReconnectAfter, {});
            m_isRunningAgyServerOp = AgyLink::SetServerEnabled(m_agyServerOp, m_shared.agyProgram, name, true); // the default account, where it was turned off, also when another one is active by now
        } else {
            m_agyServersBuffer.clear();
            m_isAskingAgyServers = AgyLink::AskServers(m_agyServers, m_shared.AgyOfTheDefaultAccount());
        }
    }
    if (m_isAskingAgyAside) {
        const bool isAlive = m_agyAside.IsRunning();
        for (const std::string& line : m_agyAside.ReadLines()) m_agyAsideBuffer += (m_agyAsideBuffer.empty() ? "" : "\n") + line;
        if (!isAlive && !m_agyAside.IsRunning()) {
            m_isAskingAgyAside = false;
            const std::string reply = std::exchange(m_agyAsideBuffer, {});
            if (!reply.empty()) m_timeline.Add(Kind::Local, reply);
            else m_timeline.Add(Kind::Problem, "No response received for side question");
        }
    }
    if (m_isAskingAgyTitle) {
        const bool isAlive = m_agyTitle.IsRunning();
        for (const std::string& line : m_agyTitle.ReadLines()) m_agyTitleBuffer += (m_agyTitleBuffer.empty() ? "" : " ") + line;
        if (!isAlive && !m_agyTitle.IsRunning()) {
            m_isAskingAgyTitle = false;
            std::string generated = std::exchange(m_agyTitleBuffer, {});
            if (const size_t first = generated.find_first_not_of(" \t\r\n\"'"); first != std::string::npos) {
                const size_t last = generated.find_last_not_of(" \t\r\n\"'.");
                generated = generated.substr(first, last - first + 1);
            } else {
                generated.clear();
            }
            if (!generated.empty() && !m_isNamed) m_title = generated, m_hasAskedTitle = true, Changed();
        }
    }
    const bool isRunning = m_link && m_link->IsRunning();
    const bool sleeps = m_work.LimitUntil() && !m_isWorking && m_timeline.Agents().empty() && m_timeline.Background().Working() == 0;
    if (sleeps) app.host.WakeIn(static_cast<double>(std::max<int64_t>(1, m_work.LimitUntil() - Now())));
    else if (!isRunning && (m_work.State() == Work::Rest::Working || m_work.State() == Work::Rest::Waits)) app.host.WakeIn(kSettles);
    if (IsWorking() || IsReading() || WaitsForModel() || (isRunning && !sleeps) || m_isAskingAgyServers || m_isRunningAgyServerOp || m_isAskingAgyAside || m_isAskingAgyTitle || (!m_relayed.empty() && ImGui::GetTime() < m_relayedUntil)) app.host.Wake();
    if (m_isAtCeiling) app.host.WakeIn(kLooksAtCeiling);
}

// ─── Messages of the person ─────────────────────────────────────────────────

// ─── The ceiling of the person ──────────────────────────────────────────────

// ─── Messages of the person, and of other windows ───────────────────────────

std::string Conversation::LastLine() const {
    constexpr size_t kLongest = 200;
    const auto last = std::ranges::find(m_timeline.Entries() | std::views::reverse, Kind::Text, &ChatEntry::kind);
    if (last == m_timeline.Entries().rend()) return {};
    std::string line = last->text.substr(0, last->text.find_last_not_of(" \t\r\n") + 1);
    line = line.substr(line.rfind('\n') + 1);
    if (line.size() <= kLongest) return line;
    size_t from = line.size() - kLongest;
    while (from < line.size() && (static_cast<unsigned char>(line[from]) & 0xC0) == 0x80) ++from;
    return "..." + line.substr(from);
}

std::string StuckText(const Conversation& chat) { return "Since " + ClockText(chat.WorkKept().StuckSince()) + ". " + chat.WorkKept().Needs(); }

void Conversation::LetRest() {
    m_work.StopHere();
    m_isAtCeiling = false;
    m_timeline.Add(Kind::Notice, "It rests until you write");
    Changed();
}

void Conversation::AskTitle(const std::string& text) { // only with a process, so in a folder that is trusted
    m_title = ShortTitle(text); // until the provider gives a better one
    if (m_providerId == "antigravity") {
        Changed();
        if (!m_isAskingAgyTitle) {
            m_agyTitleBuffer.clear();
            m_isAskingAgyTitle = AgyLink::AskTitle(m_agyTitle, m_shared.AgyOfTheDefaultAccount(), m_folder, WithoutFrames(text));
        }
        return;
    }
    if (m_providerId != "claude" || !m_link) return Changed();
    m_link->AskControl({{"subtype", "generate_session_title"}, {"description", WithoutFrames(text)}, {"persist", true}}, [this](const Json& answer, const std::string&) {
        if (const std::string title = TextOf(answer, "title"); !title.empty() && !m_isNamed) m_title = title, Changed();
    });
}

void Conversation::Interrupt() {
    if (m_providerId == "claude" && m_link) // an agent that the answer waits for would end with it
        for (const RunningAgent& agent : m_timeline.Agents())
            if (!agent.isBackground && agent.owner.empty()) m_link->AskControl({{"subtype", "background_tasks"}, {"tool_use_id", agent.tool}});
    for (size_t i = m_questions.size(); i-- > 0;)
        if (m_questions[i].agent.empty()) Refuse(i, own ? kStop : "");
    m_isInterrupted = true;
    m_stopBy = ImGui::GetTime() + kStopsWithin;
    if (m_link) m_link->Interrupt();
}

void Conversation::Stop() {
    if (IsAwaited()) return GoOnWithout(false);
    if (m_briefing.IsWorking()) {
        m_briefCancelled = true;
        return;
    }
    if (!m_isWorking || (IsStopping() && !m_isStuck)) return;
    if (!IsStopping()) return Interrupt();
    m_isToldToGoOn = false;
    // The person asked twice. What it did not read goes to the next process.
    for (Queued& message : m_queue) message.isHeld = true;
    CloseProcess();
    EndTurn();
    m_wasStopped = true;
    m_work.StopHere();
    m_timeline.Add(Kind::Notice, "Interrupted");
}

void Conversation::EndTurn() {
    m_timeline.EndTurn();
    m_serverUses.EndTurn();
    // The agents that go on in the background keep their questions: their tools still wait for the person.
    std::erase_if(m_questions, [&](const Question& question) {
        if (question.isOfServer) return !m_link; // it has no line of its own, and a late yes still counts for the process that asked
        ChatEntry* entry = m_timeline.FindTool(question.id);
        if (entry && m_link && m_link->StillAsks(question.request)) return entry->tool.state = ToolUse::State::Asking, ++entry->revision, false; // of an agent of its own, which would wait for ever
        return !entry || entry->tool.state != ToolUse::State::Asking;
    });
    m_status.clear();
    m_isWorking = m_isStuck = m_endsForMessage = false;
    m_stopBy = 0;
}

void Conversation::Repeat(App& app, const std::string& notice) {
    if (!CanContinue()) return;
    if (CeilingUntil(app)) return StopAtCeiling(app); // the person asked for it, so another account may have room by now
    m_isAtCeiling = false;
    std::vector<Queued> open = std::exchange(m_open, {});
    if (std::exchange(m_isUnsent, false)) { // it stands there already
        if (!notice.empty()) m_timeline.Add(Kind::Notice, notice);
        return Send(app, std::move(open));
    }
    CloseProcess();
    if (m_providerId != "claude" && m_wasCutOff) { // as after a restart: it opens again, tells what was said, and then goes on
        m_wasCutOff = false, m_needsLoad = m_goesOnAfterStart = true;
        return Changed();
    }
    if (m_didSomething) {
        m_timeline.Add(Kind::Notice, notice.empty() ? "Going on from where it stopped" : notice + ". Going on from where it stopped");
        Send(app, {Queued{NewUuid(), Json::array({TextBlock(kGoOn)}), {}, false}});
        m_didSomething = true; // until the request ends well, what was done before still counts
        return;
    }
    // Nothing came back, so the request goes again as if it was never sent, and the history has it once.
    std::ranges::move(std::exchange(m_toldAgents, {}), std::back_inserter(m_lostAgents));
    std::vector<ChatEntry>& entries = m_timeline.Entries();
    const auto first = std::ranges::find_if(entries, [&](const ChatEntry& entry) { return (entry.kind == Kind::Person || entry.kind == Kind::Relayed) && entry.id == open.front().id; });
    const bool isCut = first != entries.end();
    if (isCut) m_cut = first->before, m_timeline.CutFrom(static_cast<size_t>(first - entries.begin()));
    if (!notice.empty()) m_timeline.Add(Kind::Notice, notice);
    for (Queued& message : open) message.id = NewUuid(), Show(message);
    if (isCut)
        for (const Queued& message : m_queue) Show(message); // they were after it, and went with the cut
    Send(app, std::move(open));
}

// ─── Another account ────────────────────────────────────────────────────────

Account& Conversation::GoesOnWith() const {
    Account* own = m_goesWith ? m_shared.accounts.Find(*m_goesWith) : nullptr;
    return own ? *own : m_shared.accounts.InUse();
}

void Conversation::FollowAccount(App& app, bool now, bool isByItself) {
    m_goesWith.reset();
    if (m_providerId != "claude") return;
    // The next message starts with the account in use anyway. One that a restart cut off goes on for the person, and not in tabs that nobody looks at.
    if (m_nextSession.empty() && !m_isBlocked && (!m_wasCutOff || isByItself || m_account == m_shared.accounts.InUse().Id())) return;
    if (m_processAccount == m_shared.accounts.InUse().Id() && !m_isBlocked && (!HasOtherModel() || m_modelOfProcess == ModelOfOthers())) { // the person changed back before it left
        m_leaves = false;
        return m_isWorking || m_comesBack ? void() : SendHeld(app);
    }
    // Now is now, also in the middle of an answer: the process ends as at a restart. Claude Code takes an interrupt for the word of the person
    // to stop its agents too, and then no process resumes them.
    if (!IsReading() && !IsStopping() && (now || (!m_isWorking && (m_isBlocked || !m_timeline.HasAgentAtWork())))) return Leave(app);
    m_leaves = true;
    for (const Queued& message : m_queue) {
        if (message.isHeld || !m_link || m_providerId != "claude") continue;
        m_link->AskControl({{"subtype", "cancel_async_message"}, {"message_uuid", message.id}}, [this, id = message.id](const Json& answer, const std::string&) {
            const auto found = std::ranges::find(m_queue, id, &Queued::id);
            if (found != m_queue.end() && FlagOf(answer, "cancelled")) found->isHeld = true;
        });
    }
}

void Conversation::Leave(App& app, bool hasWord) {
    // What works behind the answer ends with the process, so Claude has to take it up again there. A conversation that is done has nothing to pay for.
    const bool hasBehind = m_wasCutOff || std::ranges::any_of(m_timeline.Agents(), &RunningAgent::ComesAlong) || std::ranges::any_of(m_timeline.Background().Shown(), [](const BackgroundTask* task) { return !task->ended && task->canStop; });
    const bool goesOn = !hasWord && (m_isWorking || m_isBlocked || (hasBehind && !m_wasStopped && !m_asksPerson && m_queue.empty())); // a message that waits goes there itself
    const std::string& notice = m_shared.accountNews;
    m_leaves = m_isBlocked = m_wasStopped = false;
    CloseProcess();
    EndTurn();
    m_questions.clear(); // of an agent that ended with it
    if (goesOn && m_open.empty()) TellToGoOn();
    if (goesOn) { // the rest goes when that ended well, because Claude Code can ask the person first if the conversation may go on there
        for (Queued& message : m_queue) message.isHeld = true;
        return Repeat(app, notice);
    }
    if (!m_timeline.Entries().empty()) m_timeline.Add(Kind::Notice, notice);
    if (std::exchange(m_isUnsent, false)) m_queue.insert(m_queue.begin(), std::make_move_iterator(m_open.begin()), std::make_move_iterator(m_open.end())), m_open.clear();
    m_isAtCeiling = false;
    SendHeld(app);
}

void Conversation::WaitsToGoOn() {
    m_goesOnAfterStart = false, m_wasCutOff = true;
    TellToGoOn();
}

// ─── What Claude Code says ──────────────────────────────────────────────────

// ─── Questions ──────────────────────────────────────────────────────────────

// ─── In the middle ──────────────────────────────────────────────────────────

// ─── Going back ─────────────────────────────────────────────────────────────

} // namespace next
