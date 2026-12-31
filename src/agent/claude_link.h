#pragma once
#include "platform/json_text.h"
#include "platform/kept_process.h"
#include "platform/process.h"
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace next {

/// Value of a field when it is text, and empty for anything else.
std::string TextOf(const Json& json, const char* name);
/// True only for a field that is there and is true.
bool FlagOf(const Json& json, const char* name);
/// The field, or null when there is none.
const Json& PartOf(const Json& json, const char* name);
double NumberOf(const Json& json, const char* name, double standard = 0);
/// JSON in one line, also when a text of it is not valid UTF-8.
std::string OneLine(const Json& json);

/// The tools of Claude Code that a review has.
inline constexpr const char* kReviewTools = "Read,Grep,Glob";

/// How Claude Code starts.
struct ClaudeStart {
    /// The program, or a script in Python that speaks as it does, for the checks.
    std::filesystem::path program;
    /// Folder of the account. Empty is the one that Claude Code uses by itself.
    std::filesystem::path account;
    /// Where it works.
    std::filesystem::path folder;
    /// The MCP server of the editor. Empty for a process that only answers questions about the account.
    std::filesystem::path server;
    std::string model;
    std::string effort;
    std::string mode;
    /// The person allowed the mode that never asks.
    bool canBypass = false;
    bool suggests = false;
    /// It is told how to spend few tokens.
    bool savesTokens = false;
    /// The cache of its agents lasts 1 hour and not 5 minutes, and costs more to write.
    bool hasHourCache = false;
    /// Tokens of the window that it counts with: it sums a conversation up a little before. 0 leaves it to Claude Code.
    int64_t compactAt = 0;
    /// Letters of the output of a command that the model gets. A longer one goes to a file. 0 leaves it to Claude Code.
    int longestOutput = 0;
    /// For the hook that looks at the model of each new agent, see ModelTable. Empty is no hook.
    std::vector<std::string> modelTable;
    /// Folder of the notes that Claude Code keeps about the project. Empty leaves them in the folder of the account.
    std::filesystem::path notes;
    /// Conversation of this process, a new one.
    std::string session;
    /// File of a conversation that it goes on with. Its history is copied to `session` and the file stays as it is.
    std::filesystem::path from;
    /// Goes on with `session` itself, which this account has.
    bool goesOn = false;
    /// It reviews what strangers wrote: it only reads, inside of `folder`, and its answer has the form of this JSON Schema. No server,
    /// hook, setting or instruction of the person or of that folder counts. Empty for any other.
    std::string schema;
    /// What a review is told about its work.
    std::string role;
    /// The whole system prompt of the assistant. It has no tool but those that the host gives to it, and no hook, setting or instruction of
    /// the person counts. Empty for any other.
    std::string system;
    /// Id of the host that its server asks, see HostIdOf.
    std::string host;
    /// The tools of such a process. Empty is none.
    std::string tools = kReviewTools;
    /// Its work is checked by a larger model, so the server offers the tool for it.
    bool handsIn = false;
    /// Another conversation started it, and only that one hands in. The lock of the steps counts for it all the same.
    bool isAgent = false;
    /// Its own tool for agents is taken away: a model of another company uses those of the editor, which the person sees and which go on after a restart.
    bool isWithoutAgents = false;
    /// Id of the conversation, for one that starts agents of the editor: its server offers the tools for them. Empty is none.
    std::string conversation;
    /// More variables, as NAME=value: those of a model of another company, which win over the login of the account.
    std::vector<std::wstring> variables;
    /// Last message of the history that counts, empty for all of it.
    std::string until;
    /// A keeper has the process, so that it goes on when the editor restarts or falls. Without one it ends with the editor.
    std::optional<KeeperPlace> keeper;
};

/// Claude Code of the person, in a process of its own that ends with the editor, unless a keeper has it. It speaks by lines of JSON, as the public
/// SDK of its agents. The editor starts the program as it is and never sees a login.
class ClaudeLink {
public:
    /// What came back, and why it did not work, which is empty when it did.
    using Reply = std::function<void(const Json& answer, const std::string& problem)>;

    /// The newest program on this computer, of the terminal or of the extension for VS Code. Empty when there is none.
    static std::filesystem::path Find();
    /// Returns why it did not start, empty when it did.
    std::string Start(const ClaudeStart& start);
    /// Takes the process that this keeper has, with its lines after this one. It costs no tokens: nothing is said to it, not even who asks.
    /// False when the keeper is gone. It has no Id until the keeper answers, which can take long on a computer that is too busy.
    bool Attach(const std::string& keeper, uint64_t after);
    /// The keeper of the process, null without one.
    KeptProcess* Kept() { return std::get_if<KeptProcess>(&m_process); }
    const KeptProcess* Kept() const { return std::get_if<KeptProcess>(&m_process); }
    bool IsRunning() const {
        return std::visit([](const auto& process) { return process.IsRunning(); }, m_process);
    }
    /// It told what it can do, so it reads what it gets.
    bool IsReady() const { return m_isReady; }
    /// Ends it in the middle of what it does. The conversation stays in its file.
    void End();
    unsigned long ExitCode() const {
        return std::visit([](const auto& process) { return process.ExitCode(); }, m_process);
    }
    /// Its process.
    unsigned long Id() const {
        return std::visit([](const auto& process) { return process.Id(); }, m_process);
    }
    /// What it said outside of JSON, for when it ends with a problem.
    const std::string& LastWords() const { return m_lastWords; }

    /// What is sent before it is ready waits, so that a picture never fills the pipe of a program that does not read yet.
    void Send(const Json& message);
    /// Asks for something of the program, such as another model.
    void Ask(Json request, Reply reply = {});
    /// Answers what the program asked.
    void Answer(const std::string& request, const Json& answer);
    /// What it said since the last time, without the answers to Ask, which go to their Reply.
    std::vector<Json> Read();

private:
    void TakeAnswer(const Json& response);
    void SendLine(const std::string& line);

    std::variant<ChildProcess, KeptProcess> m_process;
    std::map<std::string, Reply> m_replies;
    std::vector<std::string> m_waiting;
    std::string m_lastWords;
    /// Start of the names of its requests. That of a window that came back is a new one: the answers to the window before it still come.
    std::string m_asker = "editor";
    int m_requests = 0;
    bool m_isReady = false;
};

/// Runs `claude auth login` or `claude auth logout` in a terminal of its own, where the person types what it asks.
bool OpenLogin(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& account, bool isLogin);
/// Asks who is logged in with a folder. It answers with one JSON and ends.
bool AskStatus(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& account);
/// Runs `claude mcp` with these arguments in the folder of a project, which adds or removes a server for an account.
bool StartServerChange(ChildProcess& process, const std::filesystem::path& program, const std::filesystem::path& account, const std::filesystem::path& folder, std::vector<std::string> arguments);
/// System prompt shared across agent providers describing NextEditor context.
const char* EditorAgentRole();
/// A new name for a conversation or a message.
std::string NewUuid();

} // namespace next
