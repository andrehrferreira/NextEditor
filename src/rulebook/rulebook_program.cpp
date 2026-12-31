#include "rulebook/rulebook_program.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/places.h"
#include "platform/process.h"
#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <ranges>
#include <regex>
#include <string_view>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kConfig = ".rulebook/rulebook.json";
/// There before the program runs, because without an answer of its own it allows every command and every change of a file to
/// the agents of the folder. Whoever wants that says so there.
constexpr const char* kFirstConfig = R"({"permissions": {"autoApprove": false}})";

bool Exists(const fs::path& path) {
    std::error_code problem;
    return fs::exists(path, problem);
}

/// A place where npm installs for the whole computer: the folder that has node_modules, and the one of its programs.
struct NpmPlace {
    fs::path modules, programs;
};

/// The numbers of the name of a folder of Node, such as "v22.3.0".
std::vector<int> NodeVersion(const fs::path& folder) {
    std::vector<int> numbers = {0};
    for (const char letter : PathText(folder.filename()))
        if (letter >= '0' && letter <= '9') numbers.back() = numbers.back() * 10 + (letter - '0');
        else if (letter == '.') numbers.push_back(0);
    return numbers;
}

/// Where npm puts programs, also when the editor was opened by one that does not know the new PATH.
std::vector<NpmPlace> NpmPlaces() {
    std::vector<NpmPlace> places;
    if (*kProgramEnding) { // Windows has the programs beside node_modules
        for (const fs::path& folder : {FindFileInPath("rulebook.cmd").parent_path(), SettingsFolder() / "npm"})
            if (folder.is_absolute()) places.push_back({folder, folder});
        return places;
    }
    const auto add = [&](const fs::path& prefix) {
        if (prefix.is_absolute()) places.push_back({prefix / "lib", prefix / "bin"});
    };
    add(FindFileInPath("rulebook").parent_path().parent_path());
    add(HomeFolder() / ".local");
    // nvm adds its Node to PATH in the shell, which an editor opened from the menu never went through.
    const std::string given = Variable("NVM_DIR");
    const fs::path nvm = given.empty() ? HomeFolder() / ".nvm" : PathFrom(given);
    std::vector<fs::path> versions;
    std::error_code problem;
    for (fs::directory_iterator each(nvm / "versions/node", problem), end; !problem && each != end; each.increment(problem)) versions.push_back(each->path());
    std::ranges::sort(versions, [](const fs::path& a, const fs::path& b) { return NodeVersion(a) > NodeVersion(b); });
    for (const fs::path& version : versions) add(version);
    add("/usr/local");
    add("/usr");
    return places;
}

/// The object in a file. Anything else gives an empty one.
Json ReadObject(const fs::path& file) {
    Json json = Json::parse(ReadFile(file), nullptr, false);
    return json.is_object() ? json : Json::object();
}

bool IsUtf8(const std::string& text) {
    try {
        return !Json(text).dump().empty(); // the library refuses to write what is not UTF-8
    } catch (const Json::exception&) {
        return false;
    }
}

bool IsBlank(const std::string& text) { return text.find_first_not_of(" \t\r\n") == std::string::npos; }

/// The program writes these again, and starts from nothing when it cannot read what is there.
std::string WhyTextWouldBeLost(const fs::path& folder) {
    for (const char* name : {".mcp.json", ".claude/settings.json"}) {
        const std::string text = ReadFile(folder / name);
        const bool isRead = !text.starts_with("\xEF\xBB\xBF") && Json::parse(text, nullptr, false).is_object();
        if (!IsBlank(text) && !isRead) return std::format("{} is not plain JSON, and the rulebook would write it again without what is in it. Correct it first", name);
    }
    for (const char* name : {"CLAUDE.md", "AGENTS.md", "AGENTS.override.md", ".gitignore"})
        if (!IsUtf8(ReadFile(folder / name))) return std::format("{} is not in UTF-8, and its letters would be lost. Save it in UTF-8 first", name);
    // The text of a CLAUDE.md goes to AGENTS.override.md, but only once in the life of that file.
    if (Exists(folder / "CLAUDE.md") && !ReadFile(folder / "CLAUDE.md").contains("RULEBOOK:START") && ReadFile(folder / "AGENTS.override.md").contains("MIGRATED-FROM-CLAUDE-MD"))
        return "AGENTS.override.md already has the text of an older CLAUDE.md, and the one of now would not be taken. Move its text there first";
    return "";
}

using Files = std::map<std::string, std::pair<fs::file_time_type, uintmax_t>>;

/// The files that the rulebook can write, to tell what it made. The other folders of a project can be very large.
Files FilesOf(const fs::path& folder) {
    Files files;
    std::error_code problem;
    const auto add = [&](const fs::directory_entry& entry) {
        std::error_code ignored;
        if (entry.is_regular_file(ignored)) files[PathText(entry.path().lexically_relative(folder))] = {entry.last_write_time(ignored), entry.file_size(ignored)};
    };
    for (fs::directory_iterator each(folder, problem), end; !problem && each != end; each.increment(problem)) {
        const std::string name = PathText(each->path().filename());
        if (name.starts_with("AGENTS.") || name.starts_with("CLAUDE.") || name == ".gitignore" || name == ".mcp.json") add(*each);
    }
    for (const char* inside : {".rulebook", ".claude", ".github"}) {
        problem.clear();
        for (fs::recursive_directory_iterator each(folder / inside, problem), end; !problem && each != end; each.increment(problem)) {
            if (each->path().filename() == "worktrees") each.disable_recursion_pending();
            add(*each);
        }
    }
    return files;
}

constexpr const char* kClaudeSettings = ".claude/settings.json";
/// A test of Claude Code that the rulebook turns on in every folder.
constexpr const char* kAgentTeams = "CLAUDE_CODE_EXPERIMENTAL_AGENT_TEAMS";

/// What of the settings of Claude Code in a folder the rulebook changes without being asked.
struct Grants {
    /// Null when the folder has none.
    Json permissions;
    Json agentTeams;
    bool hasEnv = false;
};

Grants GrantsOf(const fs::path& folder) {
    const Json settings = ReadObject(folder / kClaudeSettings);
    Grants grants;
    if (settings.contains("permissions")) grants.permissions = settings["permissions"];
    grants.hasEnv = settings.contains("env");
    if (const Json::json_pointer teams("/env/" + std::string(kAgentTeams)); settings.contains(teams)) grants.agentTeams = settings.at(teams);
    return grants;
}

/// The rulebook gives the agents tools to use without asking (permissions.allow, and every edit with defaultMode when
/// rulebook.json has no answer), and turns on the agent teams of Claude Code. Nobody asked for them, so they go back to
/// what the folder had; of its permissions, only the rules that forbid stay. Its server of MCP stays, beside the others.
std::string KeepGrants(const fs::path& folder, const Grants& grants) {
    const fs::path file = folder / kClaudeSettings;
    const std::string text = ReadFile(file);
    Json settings = Json::parse(text, nullptr, false);
    if (!settings.is_object()) return "";
    Json permissions = grants.permissions.is_null() ? Json::object() : grants.permissions;
    const Json::json_pointer deny("/permissions/deny");
    if (permissions.is_object() && settings.contains(deny) && settings.at(deny).is_array()) permissions["deny"] = settings.at(deny);
    if (grants.permissions.is_null() && permissions.empty()) settings.erase("permissions");
    else settings["permissions"] = permissions;
    if (Json& env = settings["env"]; env.is_object()) {
        if (grants.agentTeams.is_null()) env.erase(kAgentTeams);
        else env[kAgentTeams] = grants.agentTeams;
        if (env.empty() && !grants.hasEnv) settings.erase("env");
    } else if (env.is_null()) {
        settings.erase("env");
    }
    // As the rulebook writes it.
    const std::string kept = settings.dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
    return kept == text ? "" : WriteWhole(file, kept);
}

/// Of the store, with a note for each install that is not over: the folder and the settings of Claude Code that it had. Windows
/// ends the program together with the editor, and then only the next editor can take back what it gave.
constexpr const char* kNotes = "rulebook-installs";

fs::path NoteOf(const fs::path& store, const fs::path& folder) {
    std::string path = PathText(folder.lexically_normal());
    std::ranges::transform(path, path.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    uint64_t number = 14695981039346656037ull; // FNV-1a, the same on every run
    for (const char letter : path) number = (number ^ static_cast<unsigned char>(letter)) * 1099511628211ull;
    return store / kNotes / std::format("{:016x}.json", number);
}

/// As the rulebook gives them: "Read(*)", "WebSearch".
bool IsForWholeTool(const Json& rule) {
    const std::string text = rule.is_string() ? rule.get<std::string>() : "";
    return !text.contains('(') || text.ends_with("(*)");
}

/// As KeepGrants, but some time later, when the person can have changed the file too. So only what looks like a gift of the
/// rulebook and was not in the text of before goes, and the rest stays. Returns what went wrong.
std::string TakeBackGrants(const fs::path& folder, const std::string& before) {
    const fs::path file = folder / kClaudeSettings;
    std::error_code problem;
    if (!Exists(file)) return "";
    // The rulebook empties the file before it writes it again.
    if (fs::file_size(file, problem) == 0) return before.empty() ? "" : WriteWhole(file, before);
    const Json found = Json::parse(ReadFile(file), nullptr, false);
    if (!found.is_object()) return std::format("{} cannot be read as plain JSON", kClaudeSettings);
    Json settings = found;
    const Json old = Json::parse(before, nullptr, false);
    const auto had = [&](const Json::json_pointer& place) { return old.is_object() && old.contains(place) ? old.at(place) : Json(); };
    const Json::json_pointer permissions("/permissions"), allow("/permissions/allow"), mode("/permissions/defaultMode"), env("/env"), teams("/env/" + std::string(kAgentTeams));
    if (settings.contains(allow) && settings.at(allow).is_array()) {
        const Json mine = had(allow);
        std::erase_if(settings.at(allow).get_ref<Json::array_t&>(), [&](const Json& rule) { return IsForWholeTool(rule) && !std::ranges::contains(mine, rule); });
        if (settings.at(allow).empty() && mine.is_null()) settings.at(permissions).erase("allow");
    }
    if (settings.contains(mode) && settings.at(mode) == "acceptEdits" && had(mode).is_null()) settings.at(permissions).erase("defaultMode");
    if (settings.contains(teams) && settings.at(teams) == "1") {
        if (const Json mine = had(teams); mine.is_null()) settings.at(env).erase(kAgentTeams);
        else settings.at(teams) = mine;
    }
    for (const char* part : {"permissions", "env"})
        if (settings.contains(part) && settings[part].empty() && had(Json::json_pointer("/" + std::string(part))).is_null()) settings.erase(part);
    return settings == found ? "" : WriteWhole(file, settings.dump(2) + "\n");
}

/// Ends the work of an install that was cut off, for who has the turn of its note. Returns what to tell the person. The note
/// stays when it did not work, for the next try.
std::string FinishInstall(const fs::path& note) {
    const Json json = ReadObject(note);
    const fs::path folder = PathFrom(json.value("folder", "")), config = folder / kConfig;
    std::error_code problem;
    if (folder.empty()) return std::format("The note of an install of the rulebook that was cut off cannot be read, so the agents of a folder can have permissions that nobody gave. Look at the {} of your folders, and then delete {}", kClaudeSettings, PathText(note));
    if (!Exists(folder)) {
        // On a drive that is not there now it can come back.
        if (Exists(folder.root_path())) fs::remove(note, problem);
        return "";
    }
    std::string failed = TakeBackGrants(folder, json.value("settings", ""));
    if (failed.empty() && Exists(config)) {
        // Without this file the folder counts as one that has no rulebook. It is kept, because somebody can have changed it.
        fs::path aside = config;
        aside += ".cut-off";
        if (ReadFile(config) == kFirstConfig) fs::remove(config, problem);
        else fs::rename(config, aside, problem);
        if (problem) failed = std::format("{} cannot be moved", kConfig);
    }
    if (!failed.empty()) return std::format("The install of the rulebook in {} was cut off, and its agents can have permissions that nobody gave: {}. The editor tries again when it opens", PathText(folder), failed);
    fs::remove(note, problem);
    return std::format("The install of the rulebook in {} was cut off. The permissions that it gave to the agents there were taken back, and it counts as not installed", PathText(folder));
}

/// Without the colours of a terminal.
std::string Plain(const std::string& text) {
    static const std::regex colours("\x1B\\[[0-9;]*m");
    std::string plain = std::regex_replace(text, colours, "");
    plain.erase(plain.find_last_not_of(" \t\r\n") + 1);
    return plain.substr(std::min(plain.find_first_not_of(" \t\r\n"), plain.size()));
}

/// Without what stands in comments, which is for other programs.
std::string WithoutComments(std::string text) {
    for (size_t from; (from = text.find("<!--")) != std::string::npos;) {
        const size_t to = text.find("-->", from);
        text.erase(from, to == std::string::npos ? to : to + 3 - from);
    }
    return Plain(text);
}

/// What the hook of the journal answers to an event of a conversation. It speaks as Claude Code asks it to.
std::string HookText(const RulebookProgram& program, const BriefRequest& request, Json event) {
    event["session_id"] = request.conversation;
    event["cwd"] = PathText(request.folder);
    const ProgramResult result = RunProgram(program.node, {PathText(program.package / "dist/cli/hook-main.js"), "session"}, request.folder, event.dump(-1, ' ', false, Json::error_handler_t::replace));
    const Json answer = Json::parse(result.output, nullptr, false);
    const Json::json_pointer place("/hookSpecificOutput/additionalContext");
    return answer.is_object() && answer.contains(place) && answer.at(place).is_string() ? answer.at(place).get<std::string>() : "";
}

} // namespace

RulebookProgram FindRulebook() {
    RulebookProgram program;
    for (const NpmPlace& place : NpmPlaces()) {
        const fs::path package = place.modules / "node_modules/@hivehub/rulebook";
        const std::string version = ReadObject(package / "package.json").value("version", "");
        if (version.empty() || !Exists(package / "dist/index.js")) continue;
        const std::string node = std::string("node") + kProgramEnding;
        program.node = Exists(place.programs / node) ? place.programs / node : FindFileInPath(node);
        if (program.node.empty()) continue;
        program.package = package, program.version = version;
        break;
    }
    return program;
}

RulebookFolder LookAtFolder(const fs::path& folder) {
    RulebookFolder found;
    const std::string config = ReadFile(folder / kConfig);
    found.isInstalled = !config.empty() && config != kFirstConfig;
    if (found.isInstalled) return found;
    std::error_code problem;
    const fs::path whole = fs::weakly_canonical(folder, problem), home = fs::weakly_canonical(HomeFolder(), problem);
    // A folder above the one of the person has it inside, so it is refused as well.
    for (fs::path above = home; !above.empty(); above = above.parent_path()) {
        if (fs::equivalent(above, whole, problem)) found.never = "This is your own folder, or one above it";
        if (above == above.parent_path()) break;
    }
    if (whole == whole.root_path()) found.never = "This is a whole drive";
    if (!found.never.empty()) return found;
    // The repository of this folder can have it above.
    for (fs::path above = whole; !Exists(above / ".git") && above != above.parent_path();) {
        above = above.parent_path();
        if (Exists(above / ".git") && Exists(above / kConfig)) found.never = "The repository of this folder has it already, in " + PathText(above);
    }
    if (found.never.empty() && Exists(folder / ".rulebook") && !fs::is_directory(folder / ".rulebook", problem)) found.never = "This folder has a very old rulebook. Run rulebook update in it";
    if (found.never.empty() && !CanWriteIn(folder)) found.never = "This folder cannot be written";
    return found;
}

std::vector<std::string> FinishInstalls(const fs::path& store) {
    std::vector<fs::path> notes;
    std::error_code problem;
    for (fs::directory_iterator each(store / kNotes, problem), end; !problem && each != end; each.increment(problem))
        if (each->path().extension() == ".json") notes.push_back(each->path());
    std::vector<std::string> said;
    for (const fs::path& note : notes) {
        // Another window has the turn while it installs.
        const FileTurn turn(note, 0);
        if (!turn.IsMine() || !Exists(note)) continue;
        if (std::string text = FinishInstall(note); !text.empty()) said.push_back(std::move(text));
    }
    return said;
}

RulebookInstall InstallRulebook(const RulebookProgram& program, const fs::path& folder, const fs::path& store) {
    RulebookInstall result;
    const fs::path note = store.empty() ? fs::path() : NoteOf(store, folder);
    std::optional<FileTurn> turn;
    if (!note.empty()) {
        turn.emplace(note, 0);
        if (!turn->IsMine()) result.problem = "Another window installs it now";
        // What the folder has now is not what the person gave, while an older install is not over.
        else if (Exists(note)) result.problem = FinishInstall(note);
        if (!turn->IsMine() || Exists(note)) return result;
    }
    const RulebookFolder found = LookAtFolder(folder);
    result.problem = found.isInstalled ? "This folder has it already" : !found.never.empty() ? found.never : WhyTextWouldBeLost(folder);
    if (!result.problem.empty()) return result;
    const Files before = FilesOf(folder);
    const Grants grants = GrantsOf(folder);
    const fs::path config = folder / kConfig;
    std::error_code ignored;
    if (!note.empty()) result.problem = WriteWhole(note, Json{{"folder", PathText(folder)}, {"settings", ReadFile(folder / kClaudeSettings)}}.dump());
    if (result.problem.empty()) result.problem = WriteWhole(config, kFirstConfig);
    if (!result.problem.empty()) return fs::remove(note, ignored), result;
    // TypeSafe is an outside service with a plugin for the whole computer, so it is only for who asks for it.
    const ProgramResult ran = RunProgram(program.node, {PathText(program.package / "dist/index.js"), "init", "--yes", "--lean", "--no-typesafe"}, folder);
    if (!ran.started) result.problem = "Node could not start the rulebook";
    else if (ran.code != 0) result.problem = "The rulebook stopped: " + Plain(ran.errors.empty() ? ran.output : ran.errors);
    if (ReadFile(config) == kFirstConfig) {
        if (result.problem.empty()) result.problem = "The rulebook ended without installing anything";
        fs::remove(config, ignored);
        fs::remove(config.parent_path(), ignored); // only when nothing else is in it
    }
    const std::string failed = KeepGrants(folder, grants);
    if (failed.empty()) fs::remove(note, ignored);
    else if (result.problem.empty()) result.problem = "The agents of this folder kept permissions that nobody gave: " + failed;
    for (const auto& [file, state] : FilesOf(folder)) {
        const auto old = before.find(file);
        if (old == before.end()) result.made.push_back(file);
        else if (old->second != state) result.changed.push_back(file);
    }
    return result;
}

std::string AskRulebook(const RulebookProgram& program, const fs::path& folder, const std::vector<std::string>& arguments) {
    std::vector<std::string> all = {PathText(program.package / "dist/index.js")};
    all.insert(all.end(), arguments.begin(), arguments.end());
    const ProgramResult result = RunProgram(program.node, all, folder);
    return result.started && result.code == 0 ? Plain(result.output) : "";
}

std::string AgentBrief(const RulebookProgram& program, const BriefRequest& request) {
    std::string brief;
    const auto add = [&](const std::string& title, const std::string& text) {
        if (!text.empty()) brief += (brief.empty() ? "" : "\n\n") + title + text;
    };
    if (request.isStart && !request.readsAgentsFile) {
        const bool hasAgents = Exists(request.folder / "AGENTS.md");
        for (const char* name : {hasAgents ? "AGENTS.md" : "CLAUDE.md", "AGENTS.override.md"}) add(std::format("Directives of this project, from {}:\n", name), WithoutComments(ReadFile(request.folder / name)));
    }
    if (!program.IsFound() || !Exists(request.folder / kConfig)) return brief;
    // Left by a Claude Code that started the editor, it would send the hook to another project.
    ForgetVariable("CLAUDE_PROJECT_DIR");
    if (request.isStart) add("", HookText(program, request, {{"hook_event_name", "SessionStart"}, {"source", "startup"}}));
    if (!request.request.empty()) add("", HookText(program, request, {{"hook_event_name", "UserPromptSubmit"}, {"prompt", request.request}}));
    return brief;
}

} // namespace next
