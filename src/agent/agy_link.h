#pragma once
#include "agent/agent_link.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace next {

/// Legacy provider enum kept for compatibility; Conversation tracks ProviderId() for all providers.
enum class AgentProvider { Claude, Antigravity, Acp, Codex };

/// How Antigravity (agy acp --stdio) starts.
struct AgyStart {
    /// Path to agy.exe.
    std::filesystem::path program;
    /// Optional isolated account folder for --gemini-dir / --app-data-dir.
    std::filesystem::path account;
    /// Workspace folder.
    std::filesystem::path folder;
    /// The MCP server of the editor (python/nexteditor_mcp.py).
    std::filesystem::path server;
    std::string model;
    std::string mode;
    /// Existing ACP session ID to resume, empty for a new session.
    std::string session;
    /// Whether to resume `session` via session/load.
    bool goesOn = false;
    bool canBypass = false;
};

using AgyModelInfo = ProviderModelInfo;
using AgyModeInfo = ProviderModeInfo;

/// One quota limit line reported by `agy usage`.
struct AgyUsageLimit {
    std::string group;
    std::string window;
    /// Fraction used (0.0 to 1.0). Computed as 1.0 - remaining%.
    double used = 0;
    /// Unix epoch seconds when the limit resets, 0 when unknown.
    int64_t returns = 0;
    bool disabled = false;
};

/// One MCP server entry reported by `agy mcp list`.
struct AgyMcpServer {
    std::string name;
    std::string type;
    std::string status;
    std::string command;
};

/// One saved conversation reported by `agy conversations list`.
struct AgyConversationInfo {
    std::string id;
    int64_t modified = 0;
    std::string title;
};

/// Antigravity CLI spoken to over ACP (Agent Client Protocol) JSON-RPC stdio.
/// Translates ACP notifications/requests into the same event JSON shapes that
/// Timeline and Conversation already consume from ClaudeLink.
class AgyLink {
public:
    using ModelsCallback = std::function<void(const std::vector<AgyModelInfo>& models, const std::vector<AgyModeInfo>& modes, const std::string& currentModel, const std::string& currentMode)>;
    using SessionCallback = std::function<void(const std::string& sessionId)>;

    /// Finds agy.exe on PATH or in %LOCALAPPDATA%\agy\bin\agy.exe. Empty when absent.
    static std::filesystem::path Find();

    /// Starts `agy.exe acp --stdio` and queues initialize -> session/new|load.
    /// Returns an error message on failure, empty string on success.
    std::string Start(const AgyStart& start, SessionCallback onSession = {}, ModelsCallback onModels = {});
    bool IsRunning() const { return m_process.IsRunning(); }
    bool IsReady() const { return m_isReady; }
    void End();
    unsigned long ExitCode() const { return m_process.ExitCode(); }
    const std::string& LastWords() const { return m_lastWords; }
    const std::string& SessionId() const { return m_sessionId; }

    /// Sends a user prompt turn (blocks inside content array using Claude format).
    void SendPrompt(const Json& content);
    /// Requests cancellation of the active prompt turn (session/cancel).
    void Interrupt();
    /// Changes the active model (session/set_model).
    void SetModel(const std::string& model);
    /// Changes the execution mode (session/set_mode).
    void SetMode(const std::string& mode);
    /// Changes reasoning effort / thought level (session/set_config_option).
    void SetEffort(const std::string& effort);
    /// Responds to a pending session/request_permission request.
    void AnswerPermission(const std::string& requestId, bool allow, bool always = false);

    /// Parses tab-separated output from `agy usage`.
    static std::vector<AgyUsageLimit> ParseUsage(const std::string& text);
    /// Parses tab-separated output from `agy models`.
    static std::vector<AgyModelInfo> ParseModels(const std::string& text);
    /// Launches `agy models` to fetch available models asynchronously.
    static bool AskModels(ChildProcess& process, const std::filesystem::path& program);
    /// Parses output from `agy mcp list`.
    static std::vector<AgyMcpServer> ParseServers(const std::string& text);
    /// Launches `agy mcp list` asynchronously.
    static bool AskServers(ChildProcess& process, const std::filesystem::path& program);
    /// Launches `agy mcp enable|disable <name>` asynchronously.
    static bool SetServerEnabled(ChildProcess& process, const std::filesystem::path& program, const std::string& name, bool isOn);
    /// Parses output from `agy conversations list`.
    static std::vector<AgyConversationInfo> ParseConversations(const std::string& text);
    /// Launches `agy conversations list` asynchronously.
    static bool AskConversations(ChildProcess& process, const std::filesystem::path& program, int limit = 50);
    /// Launches a read-only side question (`agy -p --output-format text /btw <question>`) asynchronously.
    static bool AskAside(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& folder, const std::string& question);
    /// Launches `agy -p --output-format text --disable-slash-commands --no-server` to generate a short conversation title.
    static bool AskTitle(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& folder, const std::string& prompt);
    /// Launches `agy login` or `agy logout` in a terminal window.
    static bool OpenLogin(ChildProcess& process, const std::filesystem::path& program, bool isLogin);
    /// Launches `agy usage` to fetch quota limits asynchronously.
    static bool AskUsage(ChildProcess& process, const std::filesystem::path& program);

    /// Reads ACP lines from stdout and returns translated Timeline/Conversation events.
    std::vector<Json> Read();

    /// Converts NextEditor/Claude mode ids to Antigravity ACP mode ids.
    static std::string ToAgyMode(const std::string& mode);
    /// Converts Antigravity ACP mode ids back to NextEditor/Claude mode ids.
    static std::string FromAgyMode(const std::string& mode);

private:
    struct PendingPermission {
        Json rpcId;
        std::string allowOnce;
        std::string allowAlways;
        std::string rejectOnce;
    };

    void SendRpc(const std::string& method, Json params, std::function<void(const Json& msg)> onReply = {});
    void SendNotification(const std::string& method, Json params);
    void HandleRpcMessage(const Json& message, std::vector<Json>& out);
    void HandleSessionUpdate(const Json& update, std::vector<Json>& out);
    void HandlePermissionRequest(const Json& message, std::vector<Json>& out);
    void CloseLiveBlock(std::vector<Json>& out);
    void OpenSession(const AgyStart& start, SessionCallback onSession, ModelsCallback onModels);
    void FlushWaiting();

    ChildProcess m_process;
    std::map<int, std::function<void(const Json&)>> m_replies;
    std::map<std::string, PendingPermission> m_permissions;
    std::vector<Json> m_waitingPrompts;
    std::string m_lastWords;
    std::string m_sessionId;
    std::string m_pendingModel;
    std::string m_pendingMode;
    std::string m_pendingEffort;
    std::string m_liveKind; // "", "text", "thinking"
    int m_nextRpcId = 1;
    int m_activePromptId = -1;
    int m_liveIndex = 0;
    bool m_isReady = false;
    bool m_turnActive = false;
    bool m_wasCancelled = false;
};

} // namespace next
