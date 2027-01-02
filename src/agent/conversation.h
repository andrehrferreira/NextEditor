#pragma once
#include "agent/account_ceiling.h"
#include "agent/accounts.h"
#include "agent/agent_link.h"
#include "agent/agy_link.h"
#include "agent/claude_link.h"
#include "agent/model_service.h"
#include "agent/own_agents.h"
#include "agent/provider_accounts.h"
#include "agent/provider_login.h"
#include "agent/thrift.h"
#include "agent/timeline.h"
#include "agent/transcripts.h"
#include "agent/work.h"
#include "platform/later.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace next {

class App;
class Conversation;
struct Verdict;

/// Since when this conversation stands still, and what it needs.
std::string StuckText(const Conversation& chat);

/// A command that begins with "/", of Claude Code, of a skill or of the project.
struct SlashCommand {
    std::string name;
    std::string detail;
    std::string hint;
};

struct ModelChoice {
    /// What Claude Code takes, such as "opus".
    std::string value;
    std::string name;
    std::string detail;
    /// How much it can think, empty when it has only one way.
    std::vector<std::string> efforts;
    bool hasAuto = false;
};

/// What all the conversations of the editor share.
struct AgentShared {
    /// How much of the week of each account the editor may use.
    AccountCeilings ceilings;
    /// The models of other companies.
    ModelService others;
    /// Claude Code, empty on a computer without it.
    std::filesystem::path program;
    /// Antigravity CLI (agy.exe), empty on a computer without it.
    std::filesystem::path agyProgram;
    /// All built-in and custom configured providers (some may have empty `program` if not installed).
    std::vector<ProviderSpec> providers;
    /// What installs the programs of Kimi and Grok, empty on a computer without it.
    std::filesystem::path npmProgram;
    Accounts accounts;
    ProviderAccounts providerAccounts;
    /// The logins of the other providers, by "provider/account". The page of the accounts and the menu of the models show the same.
    std::map<std::string, ProviderLogin, std::less<>> logins;
    /// Where the editor keeps the notes of Claude Code for all accounts. Empty leaves each account with its own.
    std::filesystem::path store;
    /// The keepers of the processes end with this one, 0 for none.
    unsigned long keepersOwner = 0;
    /// Seconds that the processes work without a window in a check, 0 for what the settings say.
    double keepersIdle = 0;
    /// What the conversations say about the last change of the account.
    std::string accountNews;
    /// What the newest process said that it can do.
    std::vector<SlashCommand> commands;
    std::vector<SlashCommand> agyCommands;
    std::vector<ModelChoice> models;
    std::vector<ModelChoice> agyModels;
    std::vector<AgyModeInfo> agyModes;
    /// Per-provider caches keyed by ProviderSpec::id for all non-Claude providers.
    std::map<std::string, std::vector<ModelChoice>, std::less<>> providerModels;
    std::map<std::string, std::vector<ProviderModeInfo>, std::less<>> providerModes;
    std::map<std::string, std::vector<SlashCommand>, std::less<>> providerCommands;
    std::vector<AgyUsageLimit> agyLimits;
    int64_t agyUsageRead = 0;
    /// The conversations that this editor wrote to. Another program can be in the middle of any of the rest.
    std::set<std::string> written;
    /// Something that the file of the editor keeps has changed.
    bool hasChanged = false;
    /// Antigravity reported that authentication is required.
    bool agyNeedsLogin = false;
    /// If the person trusts a folder. An agent of another maker starts only there: which files make it run programs is not known.
    std::function<bool(const std::filesystem::path&)> isTrusted;
    /// The servers of Claude Code that the person turned on for the agents of other makers in a folder.
    std::function<std::vector<GivenServer>(const std::filesystem::path&)> givenIn;

    /// The modes of an agent of another maker that the person may choose now. One that never asks is there only with its setting.
    std::vector<ProviderModeInfo> ModesOf(const std::string& providerId) const;

    const ProviderSpec* FindProvider(std::string_view id) const {
        for (const ProviderSpec& spec : providers)
            if (spec.id == id) return &spec;
        return nullptr;
    }
    const ProviderSpec* FindProviderByName(std::string_view name) const {
        for (const ProviderSpec& spec : providers)
            if (spec.name == name) return &spec;
        return nullptr;
    }
    /// Antigravity for its subcommands (/btw, titles, quota, lists). Nothing says that they take another account than the default one,
    /// so it is empty while another one is active: they would answer for the wrong account and send text to it.
    std::filesystem::path AgyOfTheDefaultAccount() const { return providerAccounts.ActiveFolder("antigravity").empty() ? agyProgram : std::filesystem::path(); }
    /// Why they do not run, for the person. Empty when they do, and without Antigravity.
    std::string WhyNoAgyCommands() const {
        if (agyProgram.empty() || !AgyOfTheDefaultAccount().empty()) return {};
        return "only for the default account of Antigravity, and \"" + providerAccounts.Active("antigravity").name + "\" is in use";
    }
    std::vector<const ProviderSpec*> InstalledProviders() const {
        std::vector<const ProviderSpec*> out;
        for (const ProviderSpec& spec : providers)
            if (!spec.program.empty()) out.push_back(&spec);
        return out;
    }
    const std::vector<ModelChoice>& ModelsOf(std::string_view providerId) const {
        if (providerId == "claude") return models;
        if (const auto it = providerModels.find(providerId); it != providerModels.end() && !it->second.empty()) return it->second;
        if (providerId == "antigravity") return agyModels;
        static const std::vector<ModelChoice> kEmpty;
        return kEmpty;
    }
    const std::vector<SlashCommand>& CommandsOf(std::string_view providerId) const {
        if (providerId == "claude") return commands;
        if (const auto it = providerCommands.find(providerId); it != providerCommands.end() && !it->second.empty()) return it->second;
        if (providerId == "antigravity") return agyCommands;
        static const std::vector<SlashCommand> kEmpty;
        return kEmpty;
    }
};

/// A message that is being written, or was not sent yet.
struct Draft {
    std::string text;
    std::vector<Attachment> attachments;
    /// What is open in the editor, which goes in front of the message and is not shown as part of it.
    std::string seen;
    bool IsEmpty() const { return attachments.empty() && text.find_first_not_of(" \t\r\n") == std::string::npos; }
};

/// Something that Claude Code asks before it goes on. It waits for as long as the person needs.
struct Question {
    std::string request;
    /// The use of the tool that it is about.
    std::string id;
    /// For who answers from outside of the window: one use can ask twice, for two different things.
    std::string Handle() const { return id + "/" + request; }
    /// The agent that asks. Empty for the answer itself.
    std::string agent;
    std::string tool;
    Json input;
    /// What "do not ask again" would allow, as Claude Code gave it.
    Json rules;
    std::string reason;
    /// About a tool of a server that the person gave to the agent. The operation of that server waits for the answer, and not the agent.
    bool isOfServer = false;
    /// The editor says yes to it, and not the person.
    bool isByItself = false;

    // What the person did with it until now.
    std::string message;
    /// Of a question with options: the ones that are chosen, and the text of "Other", for each part.
    std::vector<std::vector<bool>> chosen;
    std::vector<std::string> others;
    size_t part = 0;
    int marked = 0;
};

/// How much of the memory of the model is used.
struct ContextUse {
    double used = 0;
    double most = 0;
    std::vector<std::pair<std::string, double>> parts;
    double Share() const { return most > 0 ? used / most : 0; }
};

struct ServerState {
    std::string name;
    std::string state;
    std::string problem;
    std::string scope;
};

/// One conversation with Claude Code. It has a process of its own from the first message on, goes on after the editor was
/// closed, and goes on with another account without losing what was said.
class Conversation {
public:
    Conversation(AgentShared& shared, std::filesystem::path folder) : m_shared(shared), m_folder(std::move(folder)) {}

    // ─── What it is ──────────────────────────────────────────────────────
    const std::filesystem::path& Folder() const { return m_folder; }
    const std::string& Session() const { return m_session; }
    /// The same from its beginning on, with every account and maker. A fork and a handoff are other conversations.
    const std::string& Id() const { return m_id; }
    /// Set when another conversation started it. It has no tab until the person wants to see it.
    std::optional<OwnAgent> own;
    const std::string& Title() const { return m_title; }
    /// The first message, whole, for where the title is too short to tell it.
    std::string Prompt() const;
    void Rename(const std::string& title);
    /// The conversations that went on as this one, with another account or from an earlier message.
    const std::vector<std::string>& Earlier() const { return m_earlier; }
    /// Name of the account that has its file, empty for a new one.
    const std::string& AccountId() const { return m_account; }
    /// This account has its file or its process, or the next message goes there.
    bool Uses(const std::string& account) const { return (!m_file.empty() && m_account == account) || (m_link && m_processAccount == account) || m_goesWith == account; }
    bool IsNew() const { return m_timeline.Entries().empty() && m_session.empty() && m_relayed.empty() && !IsReading(); }
    Json Saved() const;
    /// Before Saved: a conversation whose first answer is still being written has its file already, and would be lost without its name.
    void KeepWhatBegan() {
        if (m_isTaken) KeepFile();
    }
    /// What Saved gave is in the file now, so the keeper of its process does not have to keep the lines before it.
    void LinesAreSaved();
    /// Its process goes on in its keeper without this window. Only after Saved is in the file, and then this one is not used any more.
    void Leave();
    /// The conversation that its program in a keeper was started with, which that program goes by. Empty without one.
    std::string KeptSession() const { return m_link && std::as_const(*m_link).Kept() ? m_nextSession : std::string(); }
    /// `goesOn` is for the start after a restart or a crash: a conversation that was working then goes on by itself.
    void Restore(const Json& saved, bool goesOn = false);

    /// Takes one from the list. Its messages are read on another thread.
    void Open(const PastConversation& past);
    /// Reads what was left out of a long one.
    void ReadAll();
    bool IsReading() const { return m_reading.IsWorking() || m_comesBack; }
    /// If its agent starts, to tell what was said before.
    bool IsLoading() const { return m_isLoading && m_link; }
    /// After a restart it goes on by itself, and did not begin yet.
    bool WillGoOn() const { return m_needsLoad || m_goesOnAfterStart; }
    bool IsCut() const { return m_isCut; }

    // ─── The work ────────────────────────────────────────────────────────
    void Update(App& app);
    /// Shows a message and sends it. In the middle of an answer Claude Code reads it as soon as it can.
    void Say(App& app, Draft draft);
    /// A message of a conversation in the window of another `project`. The person did not write it: Claude is told so, and on
    /// the screen it is not one of the person. It waits up to `agent.join-messages` for more, and goes
    /// in line as those do. `agent` is the name of the one that sent it, empty for Claude. False when Claude Code does not start.
    bool Relay(App& app, const std::string& project, const std::string& text, const std::string& agent = "");
    /// The same with a message that has its frame already. One that does not join others goes at once.
    bool RelayFramed(App& app, const std::string& from, std::string framed, bool joins, std::vector<Attachment> pictures = {});
    /// Takes one back that still waits here, because the model has read it in another way.
    void DropRelayed(const std::string& framed);
    /// Messages of other windows that are here and not sent yet.
    size_t CountRelayed() const { return m_relayed.size(); }
    /// Ends the turn, and what the person wrote meanwhile is read after it. When Claude Code does not listen in time, a second
    /// time ends its process with its agents.
    void Stop();
    /// Sends the request that did not end once more, without repeating what was already done.
    void Continue(App& app) { Repeat(app, ""); }
    /// The account of its next message: the one that it was with when the editor closed, or else the one in use.
    Account& GoesOnWith() const;
    /// The account in use is another one now. What is being answered ends first, unless it has to be `now`. What was not finished goes on there
    /// with one request, and a conversation that was done sends nothing. `isByItself` when the editor chose the account.
    void FollowAccount(App& app, bool now, bool isByItself = false);
    /// Ends the process. The next message starts another one.
    void Rest() { CloseProcess(); }
    /// The same for an agent that is over or was stopped: its turn ends too, and what it did not read is dropped, so that nothing goes on by itself.
    void EndWork();
    /// Its turn was ended before it began, and it still looks as if it works for a moment.
    bool IsEnding() const { return m_briefCancelled; }

    bool IsWorking() const { return m_isWorking || m_briefing.IsWorking(); }
    bool IsStopping() const { return m_stopBy > 0; }
    /// Its answer, or an agent behind it, uses this account of Claude now.
    bool WorksWith(const std::string& account) const { return m_link && m_processAccount == account && (m_isWorking || m_timeline.HasAgentAtWork()); }
    /// Ends its answer before it goes on with the account in use.
    bool WillLeave() const { return m_leaves; }
    /// The limit of the account ended in the middle of a request, or its login was lost.
    bool IsBlocked() const { return m_isBlocked; }
    /// It is the login that was lost.
    bool IsLoggedOut() const { return m_isBlocked && m_isLoggedOut; }
    /// The last request ended with a problem and can be sent again.
    bool CanContinue() const { return !IsWorking() && !m_open.empty(); }
    /// The last request ended with a problem that can pass by itself.
    bool HasEndedBadly() const { return m_endedBadly; }
    /// The editor itself holds it back, because its account reached the ceiling of the person. It goes on by itself when that ends.
    bool IsAtCeiling() const { return m_isAtCeiling; }
    /// Until when the ceiling of the person holds back a request that it would begin now, with its account and its model. 0 when nothing does.
    int64_t CeilingUntil(const App& app) const;
    /// It goes on when a limit ends, or when the login is back.
    bool IsAtLimit() const { return m_isAtLimit || m_isBlocked; }
    /// When it last told something, by TaskClock.
    int64_t LastSign() const { return m_lastSign; }
    /// The editor ended in the middle of its work, and nothing was sent since then.
    bool WasCutOff() const { return m_wasCutOff; }
    bool HasProgram() const { return m_link && m_link->IsRunning(); }
    /// Its agent runs since before the person turned this server on, so it does not have it yet.
    bool WaitsForServer(const GivenServer& server) const { return HasProgram() && !std::ranges::contains(m_given, server); }
    /// Its process went on without a window, and its keeper did not answer to this one yet. Stop ends that process.
    bool IsAwaited() const { return m_comesBack && m_link && m_link->IsRunning() && !m_link->Id(); }
    double WorkingSeconds() const;
    /// What the editor keeps of its work, whatever model does it.
    const Work& WorkKept() const { return m_work; }
    /// What it says with the tool `work`, and the answer to that. Throws std::runtime_error with what is wrong.
    std::string TakeWorkSaid(App& app, const Json& said);
    /// It rests until the person answers on the Board.
    bool WaitsForPerson() const { return m_work.State() == Work::Rest::Person && !IsWorking(); }
    /// It ended with work left, nothing that the editor did moved it, and only the person can.
    bool StandsStill() const { return m_work.IsStuck() && !IsWorking() && m_questions.empty(); }
    /// The end of what it said last, in one line.
    std::string LastLine() const;
    /// What a larger model said about it, after AdviseWork.
    void TakeAdvice(App& app, const Verdict& said);
    /// Only for a click of the person. It holds until the person writes.
    void LetRest();
    /// By the person, in the last turn.
    bool WasStopped() const { return m_wasStopped || m_isInterrupted; }
    /// It changed while the person looked at another one.
    bool hasNews = false;

    // ─── Questions ───────────────────────────────────────────────────────
    std::vector<Question>& Questions() { return m_questions; }
    const std::vector<Question>& Questions() const { return m_questions; }
    /// Yes. `rules` are what is allowed from now on too, null for only this time.
    void Allow(size_t index, const Json& rules, const Json& input);
    /// No. With a message it goes on in another way, and without one it stops and waits.
    void Refuse(size_t index, const std::string& message);

    // ─── What can be changed in the middle ───────────────────────────────
    AgentProvider Provider() const;
    const std::string& ProviderId() const { return m_providerId; }
    std::string ProviderName() const;
    void SetProvider(AgentProvider provider);
    void SetProvider(const std::string& providerId);
    /// Name of Claude Code, such as "acceptEdits".
    const std::string& Mode() const { return m_mode; }
    /// The one that it goes to when its answer ends, or else the one of now.
    const std::string& ModeToCome() const { return m_nextMode.empty() ? m_mode : m_nextMode; }
    void SetMode(const std::string& mode);
    /// Empty is what Claude Code chooses.
    const std::string& Model() const { return m_model; }
    const std::string& ModelInUse() const { return m_modelInUse; }
    /// A model of another company answers it.
    bool HasOtherModel() const { return m_providerId == "claude" && !GoesOnWith().service.empty(); }
    bool IsModelStarting() const;
    /// What was said waits for the way to that model, or for how much of the plan is used, and goes by itself.
    bool WaitsForModel() const { return m_modelBy > 0; }
    /// The account of Codex, Kimi or Grok with a ceiling, such as "codex/", of which the use has to be read: this works with it, or waits for the
    /// reading, or for a week of which nobody said the end. Else empty.
    std::string PlanToRead() const;
    /// The process of now has a model of another company, also while the conversation leaves it.
    bool IsProcessOfOthers() const;
    /// Which one, as its service names it.
    std::string ModelOfOthers() const { return m_otherModel.empty() ? GoesOnWith().model : m_otherModel; }
    /// The next answer comes from this one, and the answer of now ends first.
    void UseModelOfOthers(const std::string& model);
    /// What it cost at a service, in dollars. 0 while the service did not say.
    double Cost() const { return m_cost; }
    /// It stays with the account that it has when the project changes to another one.
    void KeepAccount() { m_goesWith = GoesOnWith().Id(); }
    /// It goes on with this account, whatever the project uses.
    void UseAccount(const Account& account) { m_goesWith = account.Id(); }
    /// The supervisor opened it, to do one step for a smaller model.
    bool IsHelper() const { return m_isHelper; }
    void BeHelper() { m_isHelper = true; }
    void SetModel(const std::string& model);
    const std::string& Effort() const { return m_effort; }
    void SetEffort(const std::string& effort);

    // ─── Going back ──────────────────────────────────────────────────────
    /// Puts the files as they were before this message, and then the conversation too when it `isAll`.
    void RewindFiles(App& app, size_t index, bool isAll);
    /// Forgets this message and what came after it, and gives the message back to be written again.
    Draft RewindTo(size_t index);
    /// Another conversation that has only what came before this message.
    std::unique_ptr<Conversation> ForkAt(size_t index) const;
    /// Starts a new conversation on `targetProviderId` carrying a structured handoff from this timeline up to `index`.
    std::unique_ptr<Conversation> HandOffAt(size_t index, const std::string& targetProviderId) const;

    // ─── The rest of what Claude Code tells ──────────────────────────────
    Timeline& Lines() { return m_timeline; }
    const Timeline& Lines() const { return m_timeline; }
    struct Queued {
        std::string id;
        Json content;
        Draft draft;
        /// Not in the hands of Claude Code any more, because the account changes or its process was ended.
        bool isHeld = false;
        /// What came from other windows and goes in with it: the project and the whole text. The draft is empty when the person wrote nothing.
        std::vector<std::pair<std::string, std::string>> relayed = {};
        /// It has the briefing already, or needs none.
        bool isBriefed = false;
    };
    const std::vector<Queued>& Queue() const { return m_queue; }
    /// Removes a queued message from the queue and timeline (cancelling async delivery on Claude when needed).
    void RemoveQueued(const std::string& id);
    /// Removes a queued message and restores its draft to the composer for editing.
    void EditQueued(const std::string& id);
    /// Moves a queued message to the front, stops the current turn, and sends it next.
    void SendQueuedNow(App& app, const std::string& id);
    const ContextUse& Context() const { return m_context; }
    /// Tokens that each step reads, also while it works. 0 is not known yet.
    int64_t Size() const { return m_timeline.ContextOf(""); }
    const std::string& Suggestion() const { return m_suggestion; }
    /// What it does besides writing, such as "compacting".
    const std::string& Status() const { return m_status; }
    const std::vector<ServerState>& Servers() const { return m_servers; }
    void AskServers(App& app);
    void ChangeServer(const std::string& name, bool isOn);
    void ReconnectServer(const std::string& name);
    void StopTask(const std::string& task);
    /// The agent uses a tool of a server that the person gave it. Empty is a yes, and else it is the name of the question. Throws with the reason for a no.
    std::string UseServer(App& app, const std::string& server, const std::string& tool, const Json& input);
    /// If the person said yes to that question. False while there is no answer, and throws with the reason for a no.
    bool HasYes(const std::string& question);
    /// Nobody waits for that answer any more. It comes as a message.
    void AnswerLater(const std::string& question) { m_serverUses.AnswerLater(question); }
    /// Asks something beside the conversation. The answer is not part of it.
    void AskAside(App& app, const std::string& text);

    /// What is being written for this one.
    Draft draft;
    /// Gets back what was not sent, over what is written there.
    void GiveBack(Draft given);

private:
    /// Starts the process if there is none. Returns if there is one.
    bool Start(App& app);
    /// The folder with the notes of Claude Code about this project, the same for all accounts of the person. Empty leaves it to Claude Code.
    std::filesystem::path NotesFor(App& app, const Account& account) const;
    /// What keeps its process when the editor restarts or falls (`keep.programs`), and nothing when the editor has it itself.
    std::optional<KeeperPlace> KeeperFor(App& app, const Account& account) const;
    void AskAbilities(const App& app);
    /// Takes the process that went on in its keeper without a window. False when there is none any more, and then a new one goes on.
    bool TakeProcess(const Json& saved, bool goesOn);
    /// Gives up the process that is awaited. The conversation is then as if there was none when the window opened.
    void GoOnWithout(bool goesOn);
    /// Reads what its process said since it was at rest the last time, and shows it when all of it is there.
    void ComeBack(App& app);
    /// Nothing works, waits or is asked, so the file of Claude Code has all that was said until now.
    bool IsAtRest() const;
    /// Answers what Claude Code asked about this use of a tool.
    void Answer(const std::string& request, const std::string& tool, const Json& answer);
    /// Agents of other makers tell the mode that they are truly in, and some change it only with a new process.
    void SetModeOfOther(std::string mode);
    /// The person still gives it that server, as it was when the process began.
    bool IsGiven(const GivenServer& server) const;
    /// If an agent of another maker asks nothing in this mode.
    bool IsFree(const std::string& mode) const;
    void Send(App& app, std::vector<Queued> messages);
    /// Keeps messages that the ceiling of the account does not let go, after what it stopped before.
    void KeepForCeiling(App& app, std::vector<Queued> messages);
    /// Says that it waits for the ceiling, and lets the editor look for another account.
    void StopAtCeiling(App& app);
    /// Ends the work of an account that reached its ceiling meanwhile, between two requests.
    void HoldAtCeiling(App& app);
    /// Goes on when the week is new, the person allows more, or another account or model takes it.
    void LeaveCeiling(App& app);
    /// A tool of the answer itself works or waits for a yes, so no request of it runs now.
    bool IsInTool() const;
    /// The account that its requests go to, such as "work", and the percent of its week that the editor may use.
    std::pair<std::string, int> CeilingOf() const;
    void Take(App& app, const Json& message);
    void TakePast(const ReadConversation& read);
    void BeginTurn();
    /// Claude Code began to read a message that was sent in the middle of an answer.
    void TakeReplay(const Json& message);
    void SetTaken();
    void TakeLimit(const Json& info);
    void TakeRequest(App& app, const Json& message);
    /// If the editor says yes to this question of an agent that has no such mode of its own. Before the question changes what stands in the timeline.
    bool IsSafeToAllow(const Json& asked) const;
    /// Why the lock of the steps refuses what an agent of another maker asks about, empty when it does not.
    std::string WhatShutsOther(App& app, const Json& asked) const;
    /// What to tell this agent about its long context. Usually empty.
    std::string WordOfThrift(const std::string& agent);
    void TakeResult(const Json& result);
    /// If this process wrote its file, that file is the conversation from now on.
    void KeepFile();
    /// Ends the answer and what it waits for, and no agent.
    void Interrupt();
    /// Has Claude read a message that waits: what the answer waits for goes on behind it, and only without that the answer is cut.
    void ReadNow(App& app, const std::string& id);
    /// Ends the answer so that this message is next.
    void CutFor(const std::string& id);
    void EndTurn();
    /// Ends the process, with its file as the conversation of now.
    void CloseProcess();
    /// Shows messages that go out now.
    void Show(const Queued& message);
    /// Sends what came from other windows as one message, when it waited long enough and nothing is in the way. False when it stays.
    bool SendRelayed(App& app);
    /// Lets it rest only for a reason that the editor sees, and tells it to go on otherwise.
    void KeepWorking(App& app);
    /// What the editor sees of it now, for that.
    Work::Facts FactsOfWork() const;
    /// What a message of the stream means for the record of the work.
    void FollowWork(const Json& message);
    /// The limit of its model ended the request: when it returns, in seconds since 1970.
    int64_t LimitReturns(const App& app) const;
    /// Shows a message and sends it, or keeps it for the next account.
    void Deliver(App& app, Queued message);
    /// Fetches rulebook briefing asynchronously for non-Claude providers before sending, or sends immediately.
    void SendOrBrief(App& app, Queued message);
    /// Continue, with a word about what changed.
    void Repeat(App& app, const std::string& notice);
    /// Also opens the way, when nothing did that yet. False after the longest wait, so that the start tells the problem.
    bool HasToWaitForModel(const App& app);
    /// Codex, Kimi and Grok say with no answer how much of the plan is used, and other people use it too. So with a ceiling the editor looks before
    /// it sends, unless somebody looked a short time ago. The file of the ceilings and the page of the accounts get the same reading.
    bool HasToReadPlan(const App& app) const;
    void SendWaited(App& app);
    /// Leaves the process of the old account and does what waited for that.
    /// With `hasWord` the message that waits says what to do there, so what was cut off is not taken up again.
    void Leave(App& app, bool hasWord = false);
    /// Makes what the editor says for the person the request that is open.
    void TellToGoOn();
    /// The editor ended in the middle of its work, and the person says if it goes on.
    void WaitsToGoOn();
    void SendHeld(App& app);
    void AskMeters();
    void AskTitle(const std::string& text);
    /// The same for the first message, when it was sent or waits for the ceiling.
    void TitleFrom(const App& app, const std::string& text);
    void Changed() { m_shared.hasChanged = true; }

    AgentShared& m_shared;
    std::filesystem::path m_folder;
    std::string m_providerId = "claude";
    std::unique_ptr<AgentLink> m_link;
    Timeline m_timeline;
    AgentFiles m_agentFiles;
    Later<ReadConversation> m_reading;
    bool m_isCut = false;

    /// The conversation as it is on the disk: its name, the account that has it and the file.
    std::string m_session;
    std::string m_account;
    std::filesystem::path m_file;
    /// The account that it came back with, until the person chooses one in this project.
    std::optional<std::string> m_goesWith;
    std::vector<std::string> m_earlier;
    std::string m_title;
    bool m_isNamed = false;
    /// What the process of now writes, until its file is there.
    std::string m_nextSession;
    /// The account of the process of now.
    std::string m_processAccount;
    std::filesystem::path m_processHome; ///< folder of the account of an agent of another maker, for the process that runs
    /// The model of another company that it was started with, empty for Claude.
    std::string m_modelOfProcess;
    /// The process of now has the tool that hands in a step, so the steps are locked for it.
    bool m_handsIn = false;
    /// Why something was shut, as an agent of another maker was told. Each message costs it a turn, so the same words go once until the person writes.
    std::set<std::string> m_toldShut;
    bool m_isHelper = false;
    bool m_canBypass = false;
    /// The next process goes on only from this message, and from nothing when it is empty.
    std::optional<std::string> m_cut;
    /// The files are back, and the conversation goes to this message in the next frame.
    std::optional<size_t> m_rewinds;

    /// The messages of the turn of now, or of the one that did not end.
    std::vector<Queued> m_open;
    /// Shown and sent in the middle of an answer, and not read yet, in order.
    std::vector<Queued> m_queue;
    /// Until when they wait for the way to the model of another company, or 0.
    double m_modelBy = 0;
    /// No reading came in that time, so what waited goes by the last one.
    bool m_goesUnread = false;
    /// Agents that ended with their process in the middle of the work. The next message tells it to Claude.
    std::vector<LostAgent> m_lostAgents;
    Work m_work;
    int m_todosSeen = 0;
    /// By TaskClock: when it last told something, and when the work was last looked at.
    int64_t m_lastSign = 0, m_workLooked = 0;
    /// The last request ended with a problem that can pass by itself.
    bool m_endedBadly = false;
    /// The limit of a model of another company, also in Claude Code, for which m_isBlocked is not set.
    bool m_isAtLimit = false;
    bool m_isAtCeiling = false;
    /// What is open waits for the ceiling and was never sent.
    bool m_isUnsent = false;
    /// The editor ended meanwhile, so the draft has it, and goes by itself.
    bool m_sendsDraft = false;
    /// Until when the request of now may end by itself at the ceiling, 0 while there is none to wait for, and if one ended since then.
    double m_holdBy = 0;
    bool m_isBetween = false;
    /// The words for a title that the ceiling did not let ask for.
    std::string m_titleFrom;
    /// Those that the message of this turn tells about. They count as lost until Claude took it, which `m_isTaken` says.
    std::vector<LostAgent> m_toldAgents;
    bool m_isTaken = true;
    /// Where the process of now writes, with its agents beside it. Empty for a conversation that began with it.
    std::filesystem::path m_nextFile;
    /// Compact context from the previous provider to prepend on the next message after switching providers.
    std::string m_handoff;
    /// The editor ended in the middle of its work, so it goes on when its messages are read.
    bool m_goesOnAfterStart = false;
    /// Claude was told to go on after that and did not take it yet, so the next start of the editor has to say it again.
    bool m_isToldToGoOn = false;
    bool m_wasCutOff = false;
    /// Its process was without a window for too long and ended. To go on by itself then would read the whole conversation again, and pay for
    /// it, with nobody there to read the answer. So it says that and waits for the next message.
    bool m_wasAlone = false;
    /// From other windows and not sent yet: the project and the whole text.
    std::vector<std::pair<std::string, std::string>> m_relayed;
    /// What the person sent with one of them from the phone. They go in with the next message.
    std::vector<Attachment> m_relayedPictures;
    /// Until when they wait for more, so that all go in together and the conversation is read once.
    double m_relayedUntil = 0;
    std::vector<Question> m_questions;
    bool m_isWorking = false;
    bool m_didSomething = false;
    /// The turn of now brought something of Claude itself, and not of its agents.
    bool m_hasAnswered = false;
    /// The person ended the last turn, so nothing goes on by itself.
    bool m_wasStopped = false;
    /// The turn of now is about an agent that ended at the limit.
    bool m_isBehindLimited = false;
    bool m_isInterrupted = false;
    /// The answer of now ends early for a message that the person sent. That is no stop: the work goes on with it.
    bool m_endsForMessage = false;
    /// This Claude Code can cut an answer for a message and leave the agents alone.
    bool m_canSendNow = false;
    bool m_isBlocked = false;
    bool m_isLimited = false;
    bool m_isLoggedOut = false;
    /// Claude Code wants a yes of the person before it goes on, and takes the next message for that yes. So nothing goes there by itself.
    bool m_asksPerson = false;
    /// What Claude Code calls the problem of its last message, such as "rate_limit". Empty for an answer.
    std::string m_error;
    bool m_leaves = false;
    /// It was told to stop and did not in time, so only the person ends its process.
    bool m_isStuck = false;
    double m_workingSince = 0;
    /// The number of the last line of its process when it was at rest. A window that comes back reads on from there, and so knows by itself
    /// what works, what waits and what is asked.
    uint64_t m_restLine = 0;
    /// The same, as the file of the editor has it.
    uint64_t m_savedLine = 0;
    /// What was answered since then and the lines do not show yet: the request, and the use of the tool that it was about.
    std::vector<std::pair<std::string, std::string>> m_answered;
    /// Its process is one of before, and what it said meanwhile is not on the screen yet.
    bool m_comesBack = false;
    std::vector<Json> m_back;
    /// What the file said of its work, for a window that has to go on without that process, and if it goes on by itself then.
    Json m_before;
    bool m_goesOnWithout = false;
    /// What the file says of its process while another window with the same folder has it.
    Json m_elsewhere;
    double m_stopBy = 0;

    std::string m_mode;
    /// For an agent of another maker, when its answer ends.
    std::string m_nextMode;
    std::string m_model;
    std::string m_modelInUse;
    std::string m_otherModel;
    double m_cost = 0;
    /// Its name at the address of the other models.
    const std::string m_line = NewUuid();
    std::string m_effort;
    std::string m_status;
    std::string m_suggestion;
    ContextUse m_context;
    Thrift m_thrift;
    std::vector<ServerState> m_servers;
    /// Those of Claude Code that the process of now got, of an agent of another maker.
    std::vector<GivenServer> m_given;
    ServerUses m_serverUses;
    ChildProcess m_agyServers;
    ChildProcess m_agyServerOp;
    std::string m_agyServersBuffer;
    std::string m_agyReconnectAfter;
    bool m_isAskingAgyServers = false;
    bool m_isRunningAgyServerOp = false;
    ChildProcess m_agyAside;
    std::string m_agyAsideBuffer;
    bool m_isAskingAgyAside = false;
    ChildProcess m_agyTitle;
    std::string m_agyTitleBuffer;
    bool m_isAskingAgyTitle = false;
    /// The title that was asked for is there, and one that the agent tells later does not take its place.
    bool m_hasAskedTitle = false;
    /// Its agent, which is not Claude Code, has what was said before and tells it when it starts.
    bool m_needsLoad = false;
    /// It started for that, and did not say anything yet.
    bool m_isLoading = false;
    std::string m_id = NewUuid();
    /// Stable conversation ID for rulebook brief journal tracking across provider switches.
    std::string m_briefId = NewUuid();
    bool m_hasBriefStart = false;
    /// It was told to give work to agents of its own. Only Kimi and Grok, which do not do it by themselves.
    bool m_isToldToShare = false;
    /// The process of another program than Claude Code knows kSilence.
    bool m_isToldSilence = false;
    Later<std::string> m_briefing;
    std::optional<Queued> m_briefPending;
    bool m_briefCancelled = false;
};

/// The way in which the permissions work, for people.
struct AgentMode {
    /// Name of Claude Code.
    const char* id;
    /// Short, and the same for every maker.
    const char* name;
    /// The value of the setting `agent.permission`.
    const char* title;
    const char* detail;
};
const std::vector<AgentMode>& AgentModes();

} // namespace next
