#pragma once
#include "agent/agent_link.h"
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// Generic Agent Client Protocol (ACP, JSON-RPC 2.0 over stdio) link.
/// Works with Antigravity (`agy acp --stdio`), OpenCode (`opencode acp`),
/// Gemini (`gemini --acp`), Kimi (`kimi acp`), and user-configured ACP agents.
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
    const std::string& SessionId() const { return m_sessionId; }

    void SendPrompt(const Json& content, const std::string& uuid = {}) override;
    void Interrupt() override;
    void SetModel(const std::string& model) override;
    /// Ends in one event of the mode that the agent is truly in, also when it does not take the wanted one.
    void SetMode(const std::string& mode) override;
    std::string Mode() const override { return m_isReady ? TrueMode() : ""; }
    /// Antigravity and OpenCode take the mode that never asks only when they start.
    bool NeedsNewStart(const std::string& mode) const override { return (m_isAntigravity || m_isOpenCode) && m_startedFree != (mode == "bypassPermissions"); }
    void SetEffort(const std::string& effort) override;
    void AnswerPermission(const std::string& requestId, const Json& answer) override;
    std::vector<Json> Read() override;

    /// CLI discovery helpers for built-in ACP providers.
    static std::filesystem::path FindOpenCode();
    static std::filesystem::path FindGemini();
    static std::filesystem::path FindKimi();

private:
    struct PendingPermission {
        Json rpcId;
        std::string allowOnce;
        std::string allowAlways;
        std::string rejectOnce;
        std::string question;                       ///< when its options do not fit in a yes and a no
        std::map<std::string, std::string> options; ///< of that question, their ids by their labels
    };

    void SendRpc(const std::string& method, Json params, std::function<void(const Json& msg)> onReply = {});
    void SendNotification(const std::string& method, Json params);
    void HandleRpcMessage(const Json& message, std::vector<Json>& out);
    void HandleSessionUpdate(const Json& update, std::vector<Json>& out);
    void HandlePermissionRequest(const Json& message, std::vector<Json>& out);
    void CloseLiveBlock(std::vector<Json>& out);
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
    std::string m_currentMode; ///< the true one
    std::string m_firstMode;   ///< the one that the session opened with
    std::string m_refusal;     ///< why the prompts that wait do not go
    std::string m_liveKind;    // "", "text", "thinking"
    int m_changes = 0;         ///< that the agent did not answer yet
    int m_nextRpcId = 1;
    int m_activePromptId = -1;
    int m_liveIndex = 0;
    bool m_isAntigravity = false;
    bool m_isOpenCode = false;
    bool m_canBypass = false;
    bool m_startedFree = false;
    bool m_hasFailed = false;
    bool m_skipsHistory = false; ///< the session comes again with lines that the screen has
    bool m_isReady = false;
    bool m_turnActive = false;
    bool m_wasCancelled = false;
};

} // namespace next
