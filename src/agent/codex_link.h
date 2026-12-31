#pragma once
#include "agent/agent_link.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace next {

/// OpenAI Codex CLI (`codex app-server`) JSON-RPC 2.0 stdio link.
/// Translates Codex thread/turn/item notifications and approval requests into
/// the same Timeline/Conversation JSON events used by Claude and ACP links.
class CodexLink : public AgentLink {
public:
    AgentProtocol Protocol() const override { return AgentProtocol::Codex; }

    /// Finds codex.exe / codex.cmd on PATH or standard install locations.
    static std::filesystem::path Find();

    /// Only in a folder that the person trusts: Codex hears that they do, and so reads the settings of the project.
    std::string Start(const LinkStart& start, SessionCallback onSession = {}, ModelsCallback onModels = {}) override;
    bool IsRunning() const override { return m_process.IsRunning(); }
    bool IsReady() const override { return m_isReady; }
    void End() override;
    unsigned long ExitCode() const override { return m_process.ExitCode(); }
    unsigned long Id() const override { return m_process.Id(); }
    const std::string& LastWords() const override { return m_lastWords; }

    void SendPrompt(const Json& content, const std::string& uuid = {}) override;
    void Interrupt() override;
    void SetModel(const std::string& model) override { m_model = model; }
    /// Codex takes its rights when the thread opens, so another mode waits for a new start and this only tells the one that counts.
    void SetMode(const std::string& mode) override;
    std::string Mode() const override { return m_isReady ? m_mode : ""; }
    /// Its own Auto works in a sandbox, and what it asks there is for the person.
    bool EditorFills() const override { return m_isReady && m_mode == "acceptEdits"; }
    bool StillAsks(const std::string& requestId) const override { return m_permissions.contains(requestId); }
    bool NeedsNewStart(const std::string& mode) const override;
    /// What the person can choose, without the mode that never asks.
    static const std::vector<ProviderModeInfo>& Modes();
    void SetEffort(const std::string& effort) override { m_effort = effort; }
    void AnswerPermission(const std::string& requestId, const Json& answer) override;
    std::vector<Json> Read() override;

private:
    void SendRpc(const std::string& method, Json params, std::function<void(const Json&)> onReply = {});
    void SendNotification(const std::string& method, Json params);
    void OpenThread(const LinkStart& start, SessionCallback onSession, ModelsCallback onModels);
    void HandleRpcMessage(const Json& message, std::vector<Json>& out);
    void HandleNotification(const std::string& method, const Json& params, std::vector<Json>& out);
    void HandleApprovalRequest(const std::string& method, const Json& message, std::vector<Json>& out);
    void CloseLiveBlock(std::vector<Json>& out);
    void FlushWaiting();
    void TellMode();
    /// Ends the program and the turn, with the reason for the person.
    void Fail(const std::string& why);

    ChildProcess m_process;
    std::map<int, std::function<void(const Json&)>> m_replies;
    std::map<std::string, Json> m_permissions;
    std::map<std::string, Json> m_changes; ///< of the files, by item: the question about them does not repeat them
    std::map<std::string, std::string> m_helperTurns; ///< the turn that each helper works on, by its thread
    std::vector<Json> m_events;            ///< that no message of Codex brought
    std::vector<Json> m_waitingPrompts;
    std::string m_lastWords;
    std::string m_threadId;
    std::string m_activeTurnId;
    std::string m_model;
    std::string m_mode;
    std::string m_effort;
    std::string m_liveKind; // "", "text", "thinking"
    int m_nextRpcId = 1;
    int m_liveIndex = 0;
    bool m_isReady = false;
    bool m_turnActive = false;
    bool m_stopsTurn = false; ///< as soon as the turn has a name
    bool m_isStopped = false; ///< by the person, until the next message
};

} // namespace next
