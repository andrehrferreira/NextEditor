#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// The program `rulebook` of this computer. It is made for Node, so both files are needed to start it.
struct RulebookProgram {
    std::filesystem::path node;
    /// Folder of its package.
    std::filesystem::path package;
    std::string version;

    bool IsFound() const { return !version.empty(); }
};
/// Looks in PATH and where npm puts programs. Never in the open folder, whose files are not trusted to run.
RulebookProgram FindRulebook();

/// What the person types to have the program.
inline constexpr const char* kRulebookSetup = "npm install -g @hivehub/rulebook";

/// What a folder has of the rulebook.
struct RulebookFolder {
    bool isInstalled = false;
    /// Why the rulebook never goes into this folder by itself, empty when it can.
    std::string never;
};
RulebookFolder LookAtFolder(const std::filesystem::path& folder);

struct RulebookInstall {
    /// Why it did not work, empty when it did.
    std::string problem;
    /// Paths from the folder, with "/".
    std::vector<std::string> made;
    std::vector<std::string> changed;
};
/// Installs the rulebook in a folder, which takes some seconds. The text that the person has in CLAUDE.md, AGENTS.md and the
/// other files stays: where the program could lose it, nothing is written and `problem` says why. The folder of what the editor
/// remembers, `store`, has a note while it runs, for FinishInstalls. Empty is none.
RulebookInstall InstallRulebook(const RulebookProgram& program, const std::filesystem::path& folder, const std::filesystem::path& store);
/// Takes back the permissions of installs that ended together with their editor, in every folder, and lets them count as not
/// done. To call before an agent starts. Returns what to tell the person.
std::vector<std::string> FinishInstalls(const std::filesystem::path& store);

/// Runs a command of the program in a folder and gives what it wrote, empty when it failed.
std::string AskRulebook(const RulebookProgram& program, const std::filesystem::path& folder, const std::vector<std::string>& arguments);

/// What a conversation needs from the rulebook at one of its messages.
struct BriefRequest {
    std::filesystem::path folder;
    /// Name of the conversation in the journal of the folder, the same in all of its messages.
    std::string conversation;
    /// What the person wrote.
    std::string request;
    /// The first message, which also gets the directives, the rules of the person and the names of the techniques.
    bool isStart = false;
    /// The program of this AI reads AGENTS.md by itself.
    bool readsAgentsFile = false;
};
/// Text to send before the message of the person, to an AI that does not run the hooks of the rulebook. Claude Code runs them,
/// and would get everything twice. Empty when there is nothing to say. Takes about a second, so not on the thread of the
/// interface. The message also goes into the journal of the folder, as with Claude Code.
std::string AgentBrief(const RulebookProgram& program, const BriefRequest& request);

} // namespace next
