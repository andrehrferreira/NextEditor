#pragma once
#include "agent/account_change.h"
#include "agent/conversation.h"
#include "agent/plan_usage.h"
#include "agent/relay.h"
#include "platform/later.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

class App;
class AssistantView;
struct Document;

/// Agents of other makers show only when a test names their program, until their permissions are as safe as those of Claude Code. Until
/// then the lists of settings leave out what is only for them.
constexpr bool kOthersAreReady = false;
/// These alone, before the others.
constexpr bool kIsAntigravityReady = true;
constexpr bool kIsOpenCodeReady = true;
constexpr bool kIsCodexReady = true;
constexpr bool kIsKimiReady = true;
constexpr bool kIsGrokReady = true;
/// By the name of the provider, which is its option too.
constexpr bool IsReadyProvider(std::string_view name) {
    return kOthersAreReady || name == "Claude Code" || (name == "Antigravity" && kIsAntigravityReady) || (name == "OpenCode" && kIsOpenCodeReady) || (name == "Codex" && kIsCodexReady) || (name == "Kimi" && kIsKimiReady) || (name == "Grok" && kIsGrokReady);
}
constexpr bool IsHiddenSetting(std::string_view id) {
    return (id == "agent.acp-agents" && !kOthersAreReady) || (id == "agent.provider" && !IsReadyProvider("Antigravity") && !IsReadyProvider("OpenCode") && !IsReadyProvider("Codex") && !IsReadyProvider("Kimi") && !IsReadyProvider("Grok"));
}
constexpr bool IsHiddenOption(std::string_view id, std::string_view option) { return id == "agent.provider" && !IsReadyProvider(option); }

/// Where the assistant finds what it needs. A check gives its own places and never sees those of the person.
struct AssistantPlaces {
    /// Claude Code, or what stands for it. Empty looks for the one of this computer.
    std::filesystem::path program;
    /// Antigravity CLI, or what stands for it. Empty looks for the one of this computer.
    std::filesystem::path agyProgram;
    /// OpenCode / generic ACP CLI, or what stands for it. Empty looks for the one of this computer.
    std::filesystem::path acpProgram;
    /// Codex CLI, or what stands for it. Empty looks for the one of this computer.
    std::filesystem::path codexProgram;
    /// Kimi Code and Grok, or what stands for them. Empty looks for the ones of this computer.
    std::filesystem::path kimiProgram;
    std::filesystem::path grokProgram;
    /// What installs them. Empty looks for the npm of this computer.
    std::filesystem::path npmProgram;
    /// There is none, whatever this computer has.
    bool hasNone = false;
    bool hasNoClaude = false;
    bool hasNoAgy = false;
    bool hasNoAcp = false;
    bool hasNoCodex = false;
    bool hasNoKimi = false;
    bool hasNoGrok = false;
    bool hasNoNpm = false;
    /// Folder with the accounts. Empty is none.
    std::filesystem::path home;
    /// It is the real one of the person.
    bool isOwnHome = false;
    /// Folder of what the editor remembers. Empty remembers nothing.
    std::filesystem::path store;
    /// Which of the windows without a folder this is. Each one has its own conversations.
    int number = 1;
    /// A new window without a folder: of the conversations of the last one only those come back whose message was not sent.
    bool isNew = false;
    /// The editor started again after a restart or a crash, so the conversations that were working go on.
    bool goesOn = false;
    /// The keepers of its programs end with this process, 0 for none. Only the window of a check has one.
    unsigned long keepersOwner = 0;
    /// Seconds that they work without a window in a check, 0 for what the settings say.
    double keepersIdle = 0;
};

/// A window that talks to this one: its folder, and the name of its editor, such as "UzEditor".
struct OtherWindow {
    std::filesystem::path folder;
    std::string editor;
};

/// Name of the window with the question about a folder that needs the trust of the person.
inline constexpr const char* kTrustNotice = "##trustNotice";

/// The assistant of a folder: the accounts, the conversations that are open and the ones of before. The language model is
/// the Claude Code of the person. Nothing here draws.
class Assistant {
public:
    Assistant();
    ~Assistant();
    void Open(const App& app, const AssistantPlaces& places);
    /// Writes the conversations that are open, when they changed. `isLast` is when the editor closes, and nothing can be written later.
    /// False when the file does not have them as they are now.
    bool Save(bool isLast = false);
    /// The last thing before the window closes to open again: what a keeper has goes on, and the next window takes it. Without this the
    /// programs end with their conversations, because the person closed the window.
    void Leave();
    void Update(App& app);
    /// Draws the conversation of a tab of the workbench, by the name of the tab, with the panel of its own.
    void Draw(App& app, std::string_view tab);
    /// What this conversation has beside the tabs of its group: the room for it, and then the buttons and the account.
    float FitTop(std::string_view tab, float width, float tabs);
    void DrawTop(App& app, std::string_view tab, float width);
    void AskName(std::string_view tab);
    /// Members of a JSON object for the checks.
    std::string State(const App& app) const;
    /// The person fills in the form of an MCP server, which can have keys.
    bool TypesSecret() const;
    /// What each conversation used, and each of its agents, for who watches over them.
    Json Tokens() const;
    /// The conversations whose programs are in a keeper and speak with this window. By them such a program finds its window.
    Json Keeps() const;

    // ─── Where it is seen ────────────────────────────────────────────────
    // Each open conversation is a tab of the workbench, named "agent:" and a number that stays from one start to the next.
    /// Brings the tab of the conversation to the front, or goes back to the document from its tab.
    void Toggle(App& app);
    /// Shows the tab of the active conversation with the keyboard in the box of the message. The tab opens in the next frame.
    void Focus(App& app);
    /// The same as Toggle, for the panel that still asks to go to the middle.
    void MoveToCenter(App& app) { Toggle(app); }
    /// The document that the person works with, which is not a conversation. Null when none is open.
    const Document* WorkedOn(const App& app) const;
    /// The tab in front of the window is a conversation.
    bool IsInCenter(const App& app) const;
    /// The active conversation is on the screen, and not closed or behind another tab.
    bool IsSeen() const;
    bool IsSeen(const Conversation& conversation) const;
    /// Name of the tab of a conversation.
    std::string TabName(const Conversation& conversation) const;
    /// The conversation of a tab, null when it is not open.
    Conversation* Find(std::string_view tab);
    const Conversation* Find(std::string_view tab) const;
    /// What the tab of a conversation reads.
    std::string TabTitle(std::string_view tab) const;
    /// Writes what is open or selected in the message.
    void Mention(App& app);
    /// Writes the problems of the document in the message, or the errors of the log. The person reads it and sends it.
    void Fix(App& app);
    /// Files dropped on the panel go with the message. False when they were dropped somewhere else.
    bool TakeDropped(App& app, const std::vector<std::filesystem::path>& files);

    bool HasProgram() const { return !shared.InstalledProviders().empty(); }
    /// Looks for Claude Code again, after the person installed it.
    void FindProgram();

    // ─── Conversations ───────────────────────────────────────────────────
    const std::vector<std::unique_ptr<Conversation>>& Tabs() const { return m_tabs; }
    size_t ActiveIndex() const { return m_active; }
    Conversation& Active() { return *m_tabs[m_active]; }
    const Conversation& Active() const { return *m_tabs[m_active]; }
    void Show(size_t index);
    /// Where the conversations work: the open folder, or the one of the person when none is open.
    const std::filesystem::path& Folder() const { return m_folder; }
    Conversation& New();
    /// One without a tab, for an agent of another conversation. The one that is shown stays.
    Conversation& AddQuiet();
    /// A conversation of Claude with this account that begins with `text`, in a tab of its own that does not come to the front. Its
    /// permissions are the ones that the person set, never more.
    Conversation& OpenHelper(App& app, const Account& account, const std::string& title, const std::string& text);
    /// Closes a tab. Its conversation stays in the list, and the agents that it started end and come back with it.
    void Close(size_t index);
    void Close(const Conversation& conversation) { Close(IndexOf(conversation)); }
    size_t IndexOf(const Conversation& conversation) const;
    /// The same by the name of its tab in the workbench. An agent only loses its tab, and stays with the one that started it.
    void Close(std::string_view tab);
    bool CanReopen() const { return !m_closed.empty(); }
    void Reopen();
    void Open(const PastConversation& past);
    void Fork(size_t entry);
    /// Opens a new conversation tab on `targetProviderId` carrying a handoff from the active timeline.
    void HandOff(size_t entry, const std::string& targetProviderId);

    // ─── The ones of before ──────────────────────────────────────────────
    struct Past {
        PastConversation conversation;
        bool isArchived = false;
    };
    const std::vector<Past>& History() const { return m_history; }
    bool IsLooking() const { return m_looking.IsWorking(); }
    void LookAtHistory();
    /// Out of the list, or back in it. The file of Claude Code stays where it is.
    void Archive(const std::string& session, bool isArchived);
    void Rename(const std::string& session, const std::string& title);

    // ─── What the person asks ────────────────────────────────────────────
    /// Sends what is written, with what is open in the editor.
    void Send(App& app);
    /// The words that tell Claude what is open, and nothing when the person does not want that.
    std::string Seen(App& app) const;
    /// The code that is selected in the open file, to go with the message.
    std::optional<Attachment> Selection(App& app) const;
    /// The person did not say yet that they trust the folder, and it has settings of Claude Code that run programs, or the agent is of
    /// another maker: what those run by themselves is not known, so they start in no folder before a yes.
    bool MustAskTrust(const Conversation& conversation) const;
    void Trust(const std::filesystem::path& folder);
    /// The servers of Claude Code that the person turned on for the agents of the other makers, those of this folder and those for all, also before it is trusted.
    std::vector<GivenServer> GivenFor(const std::filesystem::path& folder) const;
    /// The person turns one on, as its mark says that it is now, or off. Only a click or a key of theirs does it. A process that runs keeps what it began with.
    void GiveServer(GivenServer server, bool isOn);

    // ─── Accounts ────────────────────────────────────────────────────────
    /// Changes the account of this project, for all its conversations. What is being answered ends first, unless it has to be `now`. `why` is
    /// for a change that the person did not make at this moment, and is what the conversations say about it.
    void UseAccount(App& app, const Account& account, bool now, const std::string& why = {});
    /// The active conversation goes on with a model of a service, OpenRouter or the router of the person, and new ones of this project begin with it. The other open ones stay
    /// with what they have.
    void UseOtherModel(App& app, const std::string& service, const std::string& model);
    /// The active conversation goes on with this model of its provider. From one of another company it goes back to the account of Claude of before.
    void UseModel(App& app, const std::string& model);
    /// The account that the active conversation shows: its own one when a model of another company has to do with it, or the one of the project.
    const Account& Shown() const;
    /// Shows the panel with the page of the accounts and their limits.
    void ShowAccounts(App& app);
    // ─── Other windows ───────────────────────────────────────────────────
    /// Why no message goes between this window and another one, empty when it may. Without the other one, only what counts for
    /// this one. Each editor keeps the folders that the person trusts in it, so a window of UzEditor answers for its own.
    std::string WhyNoMessages(const OtherWindow& other = {}) const;
    /// After a refusal: asks the person about each folder that such a message needs and that they do not trust yet, once until they
    /// decide. `why` says what happened. Nothing to ask is nothing on the screen.
    void AskTrust(App& app, const OtherWindow& other, const std::string& why);
    /// The person asks for the question about the folder of this window, or did something that needs the answer: `why` says what. From an
    /// agent it does nothing.
    void AskTrust(const std::string& why = "The conversations of this window and those of other windows send messages to each other only between folders that you trust.");
    /// The person trusts the folder of this window.
    bool IsFolderTrusted() const;
    /// The question, over the window. Only the person answers it.
    void DrawTrust(App& app);
    /// The person trusts the folder of this window, as far as this window knows.
    bool IsTrusted() const;
    /// What works in this window and ends with it, one line for each conversation. Empty when it is quiet.
    std::vector<std::string> Works() const;
    /// The open conversations for the others: title, session, name of the account and what each one does.
    Json Describe() const;
    /// Gives a message of another window to a conversation, the active one without a `session`. `inARow` is how many went between
    /// the two windows since the person wrote in the other one, with this. Throws std::runtime_error with the reason of a no.
    Json TakeMessage(App& app, const OtherWindow& from, const std::string& project, const std::string& text, const std::string& session, int inARow, const std::string& agent = "");
    /// Gives a conversation what the person said for it on the bar of the assistant. Throws std::runtime_error with the reason of a no.
    Json TakeOrder(App& app, Conversation& tab, const CarriedOrder& order, std::vector<Attachment> pictures = {});
    /// What a bot sends by itself. These are no words of the person in this moment, so they end no count of messages.
    Json TakeBot(App& app, Conversation& tab, const std::string& bot, const std::string& text);
    /// Messages that went between this window and another one since the person wrote in one of them.
    int& InARow(const OtherWindow& other);

    /// Another account is being looked for, because the one in use reached its limit.
    bool IsLookingForAccount() const { return m_change.IsLooking(); }

    AgentShared shared;
    /// How much of the plans of Kimi, Codex and Grok is used, by "provider/account" as the logins of `shared`.
    std::map<std::string, PlanUsage, std::less<>> planUse;
    /// The panel was asked to put the keyboard in the field of the message.
    bool wantsFocus = false;
    /// The person took the selection out of the message, until another one is made.
    bool hidesSelection = false;
    /// A message was sent, so the screen goes to it wherever the person was reading.
    bool showsEnd = false;

private:
    /// Does this with the panel of a conversation, which is the active one meanwhile.
    void WithPanel(Conversation& conversation, const std::function<void(AssistantView&)>& work);
    /// What the editor remembers of a conversation, besides the file of Claude Code.
    struct Note {
        std::string name;
        bool isArchived = false;
        /// It went on under another name, so only the last one of them is in the list.
        bool isReplaced = false;
    };
    struct Watched {
        bool wasWorking = false;
        bool wasAsking = false;
    };
    struct TrustQuestion {
        std::string folder;
        std::string why;
    };
    /// The folders that a message between the two windows needs and that the person did not say they trust.
    std::vector<std::string> Untrusted(const OtherWindow& other) const;
    /// Throws with the reason when a conversation can take nothing from outside now.
    void CheckTakes(const Conversation& tab) const;
    /// The person said it in another window after this one read the file.
    bool IsTrustedElsewhere(const std::string& key) const;
    /// The folder of the person needs no yes.
    bool IsTrusted(const std::filesystem::path& folder) const;
    Note& NoteOf(const std::string& session);
    void UseAccountOf(const Json& project, const Json& store);
    /// Gives the accounts their ceilings, and the newest reading of their limits to this window and to the others.
    void FollowCeilings(double now);
    void ReadStore();
    /// Takes what another window saved of the accounts, and reads the file only after somebody wrote it.
    void FollowAccounts();
    /// Asks Antigravity for its models, once the store said which account is active.
    void AskAgyModels();
    /// A conversation that is not shown in the list of the tabs yet. New() is this one shown.
    Conversation& Add();
    /// Without a place among the closed ones.
    void TakeOut(size_t index);
    /// An agent has no tab of its own, so the one that started it is the active one instead.
    void LeaveAgent();
    /// Keeps the tabs of the workbench and the conversations in step.
    void FollowTabs(App& app);
    /// Opens the tab of a conversation, beside the other conversations, and brings it to the front.
    void Reveal(App& app, const Conversation& conversation);
    void FollowNews(App& app);
    /// Asks how much of the plan of the conversation that is shown is used: at its first sight, and after an answer.
    void FollowPlans(App& app);
    /// Reads how much of a plan with a ceiling is used while a conversation works with it, also one that is not shown.
    void ReadPlansAtWork(App& app);
    /// Claude answers there, or goes on by itself in a moment.
    bool GoesOn(const Conversation& tab) const { return tab.IsWorking() || (tab.IsBlocked() && m_change.IsLooking()); }
    AccountFolders AllFolders() const;

    /// The panel of each conversation, made when it is first drawn.
    std::map<const Conversation*, std::unique_ptr<AssistantView>> m_views;
    /// Panels of conversations that closed while they were drawn, which go at the start of the next frame.
    std::vector<std::unique_ptr<AssistantView>> m_dropped;
    /// Number of the tab of each conversation.
    mutable std::map<const Conversation*, int> m_keys;
    mutable int m_nextKey = 1;
    /// Frame in which each conversation was last drawn.
    std::map<const Conversation*, int> m_drawn;
    AssistantPlaces m_places;
    std::filesystem::path m_folder;
    /// Name of the conversations of this window in the store.
    std::string m_key;
    std::vector<std::unique_ptr<Conversation>> m_tabs;
    size_t m_active = 0;
    /// Name of the last document that was not a conversation.
    std::string m_document;
    /// The active conversation changed from inside of a panel or by a command, so its tab comes to the front.
    bool m_reveals = false;
    /// The conversations of before got their tabs, after the start.
    bool m_hasTabs = false;
    /// Group of the tab of the conversation that was last in front.
    int m_chatGroup = 0;
    bool m_hasAsked = false;
    std::vector<Json> m_closed;
    std::vector<Past> m_history;
    Later<std::vector<Past>> m_looking;

    // What the file of the editor keeps.
    /// The open conversations as they were last written.
    Json m_kept;
    std::set<std::string> m_trusted;
    /// The servers for the other agents, now and as they were last read or written.
    std::set<GivenServer> m_given, m_keptGiven;
    std::vector<TrustQuestion> m_trustQuestions;
    /// Folders to which the person said not now, so that a message that is tried again does not bring the question back.
    std::set<std::string> m_notNow;
    /// The list of the accounts as it was last read or written.
    Json m_accounts;
    /// Time and size of the file when the accounts of it were those of here.
    std::pair<std::filesystem::file_time_type, uintmax_t> m_storeSeen;
    Json m_providers; ///< the accounts of the other makers, as they were read or written the last time
    /// What the person chose here and is not written yet, for a project that never had a choice.
    std::optional<std::string> m_chosen;
    std::map<std::string, Note> m_notes;
    /// Those that changed since the file was written.
    std::set<std::string> m_noted;
    std::map<const Conversation*, Watched> m_watched;
    /// Conversations with a plan of Kimi or Grok that were answering in the last frame.
    std::set<const Conversation*> m_onPlan;
    std::map<std::string, int> m_inARow;
    double m_nextSave = 0;
    /// Questions that waited for the person in the frame before.
    size_t m_asked = 0;
    AccountChange m_change;
    ChildProcess m_agyModels;
    std::string m_agyModelsBuffer;
    bool m_isAskingAgyModels = false;
    ChildProcess m_agyHistory;
    std::string m_agyHistoryBuffer;
    bool m_isAskingAgyHistory = false;
    bool m_isOpen = false;
};

} // namespace next
