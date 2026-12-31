#pragma once
#include "agent/agent_link.h"
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace next {

/// Generic Agent Client Protocol (ACP, JSON-RPC 2.0 over stdio) link.
/// Works with Antigravity (`agy acp --stdio`), OpenCode (`opencode acp`),
/// Gemini (`gemini --acp`), Kimi (`kimi acp`), Grok (`grok agent stdio`), and user-configured ACP agents.
class AcpLink : public AgentLink {
public:
    AgentProtocol Protocol() const override { return AgentProtocol::Acp; }

    std::string Start(const LinkStart& start, SessionCallback onSession = {}, ModelsCallback onModels = {}) override;
    bool IsRunning() const override { return m_process.IsRunning(); }
    bool IsReady() const override { return m_isReady; }
    void End() override;
    unsigned long ExitCode() const override { return m_process.ExitCode(); }
    unsigned long Id() const override { return m_process.Id(); }
    const std::string& LastWords() const override { return m_lastWords; }

    void SendPrompt(const Json& content, const std::string& uuid = {}) override;
    void Interrupt() override;
    void SetModel(const std::string& model) override;
    /// Ends in one event of the mode that the agent is truly in, also when it does not take the wanted one.
    void SetMode(const std::string& mode) override;
    std::string Mode() const override { return m_isReady ? TrueMode() : ""; }
    bool EditorFills() const override;
    bool StillAsks(const std::string& requestId) const override { return m_permissions.contains(requestId); }
    /// Antigravity and OpenCode take the mode that never asks only when they start.
    bool NeedsNewStart(const std::string& mode) const override { return (m_isAntigravity || m_isOpenCode) && m_startedFree != (mode == "bypassPermissions"); }
    void SetEffort(const std::string& effort) override;
    void AnswerPermission(const std::string& requestId, const Json& answer) override;
    std::vector<Json> Read() override;

    /// CLI discovery helpers for built-in ACP providers.
    static std::filesystem::path FindOpenCode();
    static std::filesystem::path FindGemini();
    static std::filesystem::path FindKimi();
    static std::filesystem::path FindGrok();

private:
    struct PendingPermission {
        Json rpcId;
        std::string allowOnce;
        std::string allowAlways;
        std::string rejectOnce;
        std::string question;                       ///< when its options do not fit in a yes and a no
        std::map<std::string, std::string> options; ///< of that question, their ids by their labels
    };

    /// A tool that did not end yet.
    struct OpenTool {
        std::string name;
        bool isNamed = false; ///< by the agent, and not only by its kind
        Json input;           ///< empty until the agent tells it
    };

    /// An agent or a command of Kimi that has a row in the list of agents.
    struct Work {
        std::string task{}; ///< the id that Kimi gave it, once it is known
        bool isAgent = false;
        bool isBehind = false; ///< its turn is over and it had no result, so it goes on in the background
        bool wasCut = false;   ///< that turn was stopped or broke, so nothing says that it goes on until /tasks lists it
        std::string about{}, command{}; ///< of its input, by which /tasks names it
    };

    /// A subagent of Grok, by its own id.
    struct Subagent {
        std::string numbers; ///< what it had used at its last sign
        bool isOver = false;
    };

    void SendRpc(const std::string& method, Json params, std::function<void(const Json& msg)> onReply = {});
    void SendNotification(const std::string& method, Json params);
    void HandleRpcMessage(const Json& message, std::vector<Json>& out);
    void HandleSessionUpdate(const Json& update, std::vector<Json>& out);
    /// Grok tells its subagents in messages of its own: that one began, what it used until now, and its end.
    void TakeSubagent(const Json& update, std::vector<Json>& out);
    /// The same of a command in its background.
    void TakeCommand(const Json& update, std::vector<Json>& out);
    void TellTool(const std::string& id, const std::string& name, const Json& input, std::vector<Json>& out);
    /// Some agents, as Kimi, tell a tool first and its input in an update.
    void FillTool(const std::string& id, const Json& update, std::vector<Json>& out);
    void HandlePermissionRequest(const Json& message, std::vector<Json>& out);
    void CloseLiveBlock(std::vector<Json>& out);
    /// Kimi tells no steps of its agents, only their call and its result, so the rows of the list come from these two.
    void BeginWork(const std::string& id, const std::string& name, const Json& input, std::vector<Json>& out);
    void FollowWork(const std::string& id, const std::string& answer, bool hasFailed, std::vector<Json>& out);
    /// At the end of a turn of Kimi. It gives the result of a tool in the background only when that is over, and not at all after its turn, so
    /// a tool without a result goes on. After a turn that was cut, only one that was asked for in the background can.
    void KeepOpenWork(bool isCut, std::vector<Json>& out);
    /// Finds the works that have no id yet among the tasks that run, and ends those that are not there.
    void MatchWorks(const std::map<std::string, std::string>& tasks, std::vector<Json>& out);
    /// Asks Kimi from time to time what still works in its background, as it does not tell the end. Its program answers that and no model, so it costs no tokens.
    void AskTasks();
    /// True for the answer to that question, which is not for the screen.
    bool TakeTasks(const std::string& text, std::vector<Json>& out);
    void OpenSession(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels);
    void FlushWaiting();
    void AnswerOutcome(const PendingPermission& pending, Json outcome);

    std::string TrueMode() const;
    bool IsFree(const std::string& mode) const;
    bool IsForbidden(const std::string& mode) const { return !m_canBypass && IsFree(mode); }
    /// The mode of this agent for one of the editor: empty when the agent has no modes, and nothing when it has no such mode.
    std::optional<std::string> ModeFor(const std::string& mode) const;
    std::string NameOfMode(const std::string& mode) const;
    /// Takes the modes out of the options that the agent told. False when they are not there.
    bool TakeModes(const Json& options);
    /// Takes the id of the option for the effort, which can come or go with another model.
    void TakeEffort(const Json& options);
    /// The id of that option for those that have it and may not list it.
    const char* UnlistedEffort() const { return m_isGrok ? "reasoning_effort" : m_isAntigravity ? "thought_level" : ""; }
    /// If Kimi or Grok says by this error that it is not logged in.
    bool IsLoginMissing(const Json& message) const;
    /// The reason in an error of the agent, for the person.
    std::string WhyOf(const Json& message) const;
    /// Tells the mode, or stops the agent when it never asks and the person did not allow that.
    void CheckMode();
    void MissMode(const std::string& mode, const std::string& why);
    /// Changes the agent. The prompts wait until it answered, because the answer can bring another mode.
    void Configure(const std::string& method, Json params, std::function<void(const Json&)> onReply = {});
    /// Ends the program and the turn, with the reason for the person.
    void Fail(const std::string& why);

    ChildProcess m_process;
    std::map<int, std::function<void(const Json&)>> m_replies;
    std::map<std::string, PendingPermission> m_permissions;
    std::map<std::string, OpenTool> m_openTools; ///< by their ids
    std::map<std::string, Work> m_works;         ///< by the ids of their rows
    std::map<std::string, Subagent> m_subagents;
    std::set<std::string> m_commands; ///< of Grok, that work in the background
    std::set<std::string> m_askedTasks;          ///< those that worked when the question went, by their rows
    std::vector<Json> m_waitingPrompts;
    std::vector<Json> m_events; ///< that no message of the agent brought
    std::vector<ProviderModeInfo> m_availableModes;
    std::string m_lastWords;
    std::string m_sessionId;
    std::string m_pendingModel;
    std::string m_pendingMode;
    std::string m_pendingEffort;
    std::string m_modelConfigId;
    std::string m_modeConfigId;
    std::string m_effortConfigId; ///< empty when the agent, or its model, has no effort to choose
    std::string m_currentMode; ///< the true one
    std::string m_firstMode;   ///< the one that the session opened with
    std::string m_editorMode;  ///< the wish for a mode that the agent does not have, which the editor answers for in its usual one
    std::string m_refusal;     ///< why the prompts that wait do not go
    std::string m_liveKind;    // "", "text", "thinking"
    int m_changes = 0;         ///< that the agent did not answer yet
    int m_nextRpcId = 1;
    int m_activePromptId = -1;
    int m_tasksPromptId = -1; ///< of the question about the tasks
    std::chrono::steady_clock::time_point m_tasksSeen;
    std::chrono::duration<double> m_asksTasksEvery{};
    int m_liveIndex = 0;
    std::string m_provider;
    bool m_isAntigravity = false;
    bool m_isOpenCode = false;
    bool m_isKimi = false;
    bool m_isGrok = false;
    bool m_handsIn = false; ///< its steps are checked, so it has to ask
    bool m_canBypass = false;
    bool m_startedFree = false;
    bool m_hasFailed = false;
    bool m_skipsHistory = false; ///< the session comes again with lines that the screen has
    bool m_isLoading = false;    ///< what comes now happened before
    bool m_listsTasks = false;   ///< it knows the command /tasks; one that does not would give it to the model
    bool m_isTasksHeard = false; ///< the answer to the question came
    bool m_seeksTasks = false;   ///< of a session that goes on, or of a tool that went to the background by itself, whose tasks have no rows yet
    bool m_isReady = false;
    bool m_turnActive = false;
    bool m_wasCancelled = false;
};

} // namespace next
