#pragma once
#include "agent/accounts.h"
#include "agent/agent_link.h"
#include "agent/agy_link.h"
#include "agent/claude_link.h"
#include "agent/model_service.h"
#include "agent/provider_accounts.h"
#include "agent/thrift.h"
#include "agent/timeline.h"
#include "agent/transcripts.h"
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
    /// The models of other companies.
    ModelService others;
    /// Claude Code, empty on a computer without it.
    std::filesystem::path program;
    /// Antigravity CLI (agy), empty on a computer without it.
    std::filesystem::path agyProgram;
    /// All built-in and custom configured providers (some may have empty `program` if not installed).
    std::vector<ProviderSpec> providers;
    Accounts accounts;
    ProviderAccounts providerAccounts;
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
    std::string tool;
    Json input;
    /// What "do not ask again" would allow, as Claude Code gave it.
    Json rules;
    std::string reason;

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
    const std::string& Title() const { return m_title; }
    /// The first message, whole, for where the title is too short to tell it.
    std::string Prompt() const;
    void Rename(const std::string& title);
    /// The conversations that went on as this one, with another account or from an earlier message.
    const std::vector<std::string>& Earlier() const { return m_earlier; }
    /// Name of the account that has its file, empty for a new one.
    const std::string& AccountId() const { return m_account; }
    bool IsNew() const { return m_timeline.Entries().empty() && m_session.empty() && !IsReading(); }
    Json Saved() const;
    /// `goesOn` is for the start after a restart or a crash: a conversation that was working then goes on by itself.
    void Restore(const Json& saved, bool goesOn = false);

    /// Takes one from the list. Its messages are read on another thread.
    void Open(const PastConversation& past);
    /// Reads what was left out of a long one.
    void ReadAll();
    bool IsReading() const { return m_reading.IsWorking(); }
    bool IsCut() const { return m_isCut; }

    // ─── The work ────────────────────────────────────────────────────────
    void Update(App& app);
    /// Shows a message and sends it. In the middle of an answer Claude Code reads it as soon as it can.
    void Say(App& app, Draft draft);
    /// A message of a conversation in the window of another `project`. The person did not write it: Claude is told so, and on
    /// the screen it is not one of the person. It goes in line as those do. False when Claude Code does not start.
    bool Relay(App& app, const std::string& project, const std::string& text);
    /// Ends the turn, and what the person wrote meanwhile is read after it. When Claude Code does not listen in time, a second
    /// time ends its process with its agents.
    void Stop();
    /// Sends the request that did not end once more, without repeating what was already done.
    void Continue(App& app) { Repeat(app, ""); }
    /// The account of its next message: the one that it was with when the editor closed, or else the one in use.
    Account& GoesOnWith() const;
    /// The account in use is another one now. What is being answered ends first, unless it has to be `now`.
    void FollowAccount(App& app, bool now);
    /// Ends the process. The next message starts another one.
    void Rest() { CloseProcess(); }

    bool IsWorking() const { return m_isWorking; }
    bool IsStopping() const { return m_stopBy > 0; }
    /// Ends its answer before it goes on with the account in use.
    bool WillLeave() const { return m_leaves; }
    /// The limit of the account ended in the middle of a request.
    bool IsBlocked() const { return m_isBlocked; }
    /// The last request ended with a problem and can be sent again.
    bool CanContinue() const { return !m_isWorking && !m_open.empty(); }
    /// The editor ended in the middle of its work, and nothing was sent since then.
    bool WasCutOff() const { return m_wasCutOff; }
    double WorkingSeconds() const;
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
    /// Which one, as its service names it.
    std::string ModelOfOthers() const { return m_otherModel.empty() ? GoesOnWith().model : m_otherModel; }
    /// The next answer comes from this one, and the answer of now ends first.
    void UseModelOfOthers(const std::string& model);
    /// What it cost at a service, in dollars. 0 while the service did not say.
    double Cost() const { return m_cost; }
    /// It stays with the account that it has when the project changes to another one.
    void KeepAccount() { m_goesWith = GoesOnWith().Id(); }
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
        /// Project of the window that sent it, empty for the person.
        std::string from = {};
    };
    const std::vector<Queued>& Queue() const { return m_queue; }
    /// Removes a queued message from the queue and timeline (cancelling async delivery on Claude when needed).
    void RemoveQueued(const std::string& id);
    /// Removes a queued message and restores its draft to the composer for editing.
    void EditQueued(const std::string& id);
    /// Moves a queued message to the front, stops the current turn, and sends it next.
    void SendQueuedNow(App& app, const std::string& id);
    const ContextUse& Context() const { return m_context; }
    const std::string& Suggestion() const { return m_suggestion; }
    /// What it does besides writing, such as "compacting".
    const std::string& Status() const { return m_status; }
    const std::vector<ServerState>& Servers() const { return m_servers; }
    void AskServers(App& app);
    void ChangeServer(const std::string& name, bool isOn);
    void ReconnectServer(const std::string& name);
    void StopTask(const std::string& task);
    /// Asks something beside the conversation. The answer is not part of it.
    void AskAside(App& app, const std::string& text);

    /// What is being written for this one.
    Draft draft;
    /// Gets back what was not sent, over what is written there.
    void GiveBack(Draft given);

private:
    /// Starts the process if there is none. Returns if there is one.
    bool Start(App& app);
    void AskAbilities();
    /// Agents of other makers tell the mode that they are truly in, and some change it only with a new process.
    void SetModeOfOther(std::string mode);
    /// If an agent of another maker asks nothing in this mode.
    bool IsFree(const std::string& mode) const;
    void Send(App& app, std::vector<Queued> messages);
    void Take(App& app, const Json& message);
    void TakePast(const ReadConversation& read);
    void BeginTurn();
    /// Claude Code began to read a message that was sent in the middle of an answer.
    void TakeReplay(const Json& message);
    void SetTaken();
    void TakeLimit(const Json& info);
    void TakeRequest(App& app, const Json& message);
    /// What to tell this agent about its long context. Usually empty.
    std::string WordOfThrift(const std::string& agent);
    void TakeResult(const Json& result);
    /// If this process wrote its file, that file is the conversation from now on.
    void KeepFile();
    void Interrupt();
    void EndTurn();
    /// Ends the process, with its file as the conversation of now.
    void CloseProcess();
    /// Shows messages that go out now.
    void Show(const Queued& message);
    /// Shows a message and sends it, or keeps it for the next account.
    void Deliver(App& app, Queued message);
    /// Continue, with a word about what changed.
    void Repeat(App& app, const std::string& notice);
    /// Leaves the process of the old account and does what waited for that.
    void Leave(App& app);
    void SendHeld(App& app);
    void AskMeters();
    void AskTitle(const std::string& text);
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
    /// The model of another company that it was started with, empty for Claude.
    std::string m_modelOfProcess;
    bool m_canBypass = false;
    /// The next process goes on only from this message, and from nothing when it is empty.
    std::optional<std::string> m_cut;
    /// The files are back, and the conversation goes to this message in the next frame.
    std::optional<size_t> m_rewinds;

    /// The messages of the turn of now, or of the one that did not end.
    std::vector<Queued> m_open;
    /// Shown and sent in the middle of an answer, and not read yet, in order.
    std::vector<Queued> m_queue;
    /// Agents that ended with their process in the middle of the work. The next message tells it to Claude.
    std::vector<LostAgent> m_lostAgents;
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
    /// From other windows, for when the messages of before are read: the project and the whole text.
    std::vector<std::pair<std::string, std::string>> m_relayed;
    std::vector<Question> m_questions;
    bool m_isWorking = false;
    bool m_didSomething = false;
    bool m_isInterrupted = false;
    bool m_isBlocked = false;
    bool m_isLimited = false;
    bool m_leaves = false;
    bool m_goesOnThere = false;
    /// It was told to stop and did not in time, so only the person ends its process.
    bool m_isStuck = false;
    double m_workingSince = 0;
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
    bool m_needsAgyLoad = false;
};

/// The way in which the permissions work, for people.
struct AgentMode {
    /// Name of Claude Code.
    const char* id;
    const char* title;
    const char* detail;
};
const std::vector<AgentMode>& AgentModes();

} // namespace next
