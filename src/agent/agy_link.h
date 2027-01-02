#pragma once
#include "agent/agent_link.h"
#include "platform/process.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// Legacy provider enum kept for compatibility; Conversation tracks ProviderId() for all providers.
enum class AgentProvider { Claude, Antigravity, Acp, Codex };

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

/// What Antigravity tells and does through the subcommands of its CLI. Its conversations go through AcpLink.
/// Not one of them says for which account it is, so the program comes from AgentShared::AgyOfTheDefaultAccount.
class AgyLink {
public:
    /// Finds agy.exe on PATH or in %LOCALAPPDATA%\agy\bin\agy.exe. Empty when absent.
    static std::filesystem::path Find();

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
    /// Launches a read-only side question (`agy -p /btw <question> --output-format text`) asynchronously.
    static bool AskAside(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& folder, const std::string& question);
    /// Launches `agy -p <prompt> --output-format text --disable-slash-commands --no-server` to generate a short conversation title.
    static bool AskTitle(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& folder, const std::string& prompt);
    /// Launches `agy usage` to fetch quota limits asynchronously (for an extra account on POSIX, isolates via HOME).
    static bool AskUsage(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& accountFolder = {});

    /// Cross-platform OS keyring helpers for Antigravity's single unified Google OAuth slot
    /// (libsecret on Linux, Windows Credential Manager on Windows).
    static std::optional<std::string> ReadActiveSecret();
    static bool WriteActiveSecret(const std::string& secret);
    static bool ClearActiveSecret();
    static bool HasSavedSecretFor(const std::string& accountId);
    static bool SaveActiveSecretFor(const std::string& accountId);
    static bool ActivateSecretFor(const std::string& accountId);
    static bool ForgetSecretFor(const std::string& accountId);
};

} // namespace next
