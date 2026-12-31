#pragma once
#include "agent/claude_link.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// Underlying wire protocol used to talk to an agent CLI.
enum class AgentProtocol { Claude, Acp, Codex };

/// A model reported by a provider at session startup or via model listing.
struct ProviderModelInfo {
    std::string id;
    std::string name;
};

/// An execution mode reported by a provider at session startup.
struct ProviderModeInfo {
    std::string id;
    std::string name;
    std::string description;
};

/// Built-in or user-configured agent provider descriptor.
struct ProviderSpec {
    std::string id;
    std::string name;
    AgentProtocol protocol = AgentProtocol::Acp;
    std::filesystem::path program;
    std::vector<std::string> args;
    /// Environment variable pointing to the isolated account/config directory (never reads credentials).
    std::string envHomeVar;
    /// Arguments passed to the CLI to open an interactive login in a terminal.
    std::vector<std::string> loginArgs;
    std::vector<std::string> logoutArgs;
    /// Arguments that make the CLI say if it is logged in. Each one says it in its own words, which ProviderLogin knows. Empty when it has no such command.
    std::vector<std::string> statusArgs;
    bool isCustom = false;
    /// True when the provider CLI reads AGENTS.md / AGENTS.override.md on its own.
    bool readsAgentsFile = false;
};

/// How any agent starts: all that Claude Code gets, which so goes to it whole, and what only the others need.
struct LinkStart : ClaudeStart {
    std::string providerId;
    std::vector<std::string> args;
    std::string envHomeVar;
    /// The screen already shows this conversation, so an agent that tells it again when it goes on is not heard.
    bool hasLines = false;
    /// How long Kimi waits between two questions about what works in its background, in seconds.
    double asksTasksEvery = 15;
};

/// If an agent in this mode does everything with no question. The protocols have no field that says so: it is a guess from the words of its id, name and
/// description. One that only changes files without a question is not such a mode.
/// The words of a command. Quotes hold words with spaces together.
std::vector<std::string> SplitCommandLine(std::string_view text);
bool NeverAsks(std::string_view id, std::string_view name = {}, std::string_view description = {});

/// The agents that the editor knows by itself, still without the place of their program.
std::vector<ProviderSpec> KnownProviders();

/// Grok as that list has it.
ProviderSpec GrokProvider();

/// The answer to a request of an agent that the editor does not know, on one line. Without one the agent waits for ever, and its turn too.
std::string AnswerToUnknown(const Json& request);

/// Common interface implemented by Claude, ACP, and Codex links.
/// Every implementation translates wire messages into the same Timeline/Conversation JSON events.
class AgentLink {
public:
    using Reply = ClaudeLink::Reply;
    using SessionCallback = std::function<void(const std::string& sessionId)>;
    using ModelsCallback = std::function<void(const std::vector<ProviderModelInfo>& models, const std::vector<ProviderModeInfo>& modes, const std::string& currentModel, const std::string& currentMode)>;

    virtual ~AgentLink() = default;

    virtual AgentProtocol Protocol() const = 0;
    virtual std::string Start(const LinkStart& start, SessionCallback onSession = {}, ModelsCallback onModels = {}) = 0;
    virtual bool IsRunning() const = 0;
    virtual bool IsReady() const = 0;
    virtual void End() = 0;
    virtual unsigned long ExitCode() const = 0;
    /// Its process, for the guard of the computer.
    virtual unsigned long Id() const = 0;
    virtual const std::string& LastWords() const = 0;

    /// Sends a user prompt turn (Claude-format content string or content block array).
    virtual void SendPrompt(const Json& content, const std::string& uuid = {}) = 0;
    virtual void Interrupt() = 0;
    virtual void SetModel(const std::string& model) = 0;
    /// A link that is not of Claude tells the mode that it is truly in, by an event "status" with permissionMode.
    virtual void SetMode(const std::string& mode) = 0;
    /// The mode that the agent is truly in. Empty when that is not known.
    virtual std::string Mode() const { return {}; }
    /// If the editor says yes for the agent in the mode of now, because the agent has no such mode and asks about everything.
    virtual bool EditorFills() const { return false; }
    /// If the agent still waits for the answer to this question.
    virtual bool StillAsks(const std::string&) const { return false; }
    /// If this mode counts only after the program starts again.
    virtual bool NeedsNewStart(const std::string&) const { return false; }
    virtual void SetEffort(const std::string& effort) = 0;
    /// Answers a pending permission/tool approval request.
    /// `answer` uses Claude control_response shape: {"behavior":"allow"|"deny", "updatedPermissions":..., "message":...}.
    virtual void AnswerPermission(const std::string& requestId, const Json& answer) = 0;
    /// Says that the editor does not answer a request of another kind.
    virtual void Decline(const std::string&) {}
    /// Sends a protocol control request (supported natively by Claude; optional elsewhere).
    virtual void AskControl(const Json& request, const Reply& reply = {});
    /// Reads new wire messages and returns translated Timeline/Conversation JSON events.
    virtual std::vector<Json> Read() = 0;

    /// Takes the process that this keeper has, with its lines after this one, as ClaudeLink::Attach. False for one that no keeper can have.
    virtual bool Attach(const std::string&, uint64_t) { return false; }
    /// The keeper of the process, null without one.
    virtual KeptProcess* Kept() { return nullptr; }
    const KeptProcess* Kept() const { return const_cast<AgentLink*>(this)->Kept(); }
};

/// Wraps ClaudeLink behind the unified AgentLink interface.
class ClaudeLinkAdapter : public AgentLink {
public:
    AgentProtocol Protocol() const override { return AgentProtocol::Claude; }
    std::string Start(const LinkStart& start, SessionCallback onSession = {}, ModelsCallback onModels = {}) override;
    bool IsRunning() const override { return m_link.IsRunning(); }
    bool IsReady() const override { return m_link.IsReady(); }
    void End() override { m_link.End(); }
    unsigned long ExitCode() const override { return m_link.ExitCode(); }
    unsigned long Id() const override { return m_link.Id(); }
    const std::string& LastWords() const override { return m_link.LastWords(); }

    void SendPrompt(const Json& content, const std::string& uuid = {}) override;
    void Interrupt() override { m_link.Ask({{"subtype", "interrupt"}, {"spare_background_tasks", true}}); }
    void SetModel(const std::string& model) override { m_link.Ask({{"subtype", "set_model"}, {"model", model.empty() ? "default" : model}}); }
    void SetMode(const std::string& mode) override { m_link.Ask({{"subtype", "set_permission_mode"}, {"mode", mode}}); }
    void SetEffort(const std::string& effort) override { m_link.Ask({{"subtype", "apply_flag_settings"}, {"settings", {{"effortLevel", effort.empty() ? Json() : Json(effort)}}}}); }
    void AnswerPermission(const std::string& requestId, const Json& answer) override { m_link.Answer(requestId, answer); }
    void Decline(const std::string& requestId) override { m_link.Send({{"type", "control_response"}, {"response", {{"subtype", "error"}, {"request_id", requestId}, {"error", "The editor does not answer this"}}}}); }
    void AskControl(const Json& request, const Reply& reply = {}) override { m_link.Ask(request, reply); }
    std::vector<Json> Read() override { return m_link.Read(); }
    bool Attach(const std::string& keeper, uint64_t after) override { return m_link.Attach(keeper, after); }
    KeptProcess* Kept() override { return m_link.Kept(); }

private:
    ClaudeLink m_link;
};

/// The variables for the program of an agent: `homeVariable` says where its account is, and a batch file takes no program from the folder
/// where it runs, which is the one of the project. `settings`, a name and its text, is one more. Empty when it gets those of the editor as they are.
std::wstring VariablesOfAgent(const std::filesystem::path& program, const std::string& homeVariable, const std::filesystem::path& home, const std::pair<std::string, std::string>& settings = {});

/// Prepares a script (.py) or batch (.cmd/.bat) command for ChildProcess::Start.
bool PrepareProgramLaunch(std::filesystem::path& program, std::vector<std::string>& arguments);

/// Searches PATH and then the usual places of installers for a CLI executable, by the whole names of the files.
std::filesystem::path FindCliOnSystem(const std::vector<std::string>& names, const std::vector<std::filesystem::path>& extraPaths = {});

/// Parses custom ACP agent definitions from the `agent.acp-agents` setting.
/// Supports either a JSON array of objects ({"id","name","command","args","envHomeVar","loginArgs"})
/// or newline/semicolon-separated entries of the form `Name=command arg1 arg2`.
std::vector<ProviderSpec> ParseCustomAcpAgents(std::string_view settingText);

/// Creates the appropriate AgentLink instance for the given protocol.
std::unique_ptr<AgentLink> MakeAgentLink(AgentProtocol protocol);

/// Opens an interactive login or logout terminal for any provider using an optional isolated account folder.
bool OpenProviderLogin(ChildProcess& process, const ProviderSpec& spec, const std::filesystem::path& accountFolder, bool isLogin);

} // namespace next
