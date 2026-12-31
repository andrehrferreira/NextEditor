#include "app/app.h"
#include "app/commands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "remote/operations.h"
#include "ui/file_list.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <stdexcept>

/// The editor itself: its state, its files, its commands and its log.
namespace next {
namespace {

/// Frames until a command shows what it did.
constexpr int kSettled = 3;
/// Seconds that a plugin has to start.
constexpr double kLongestStart = 10;

Json Status(App& app) {
    Json status = {{"project", app.ProjectName()}, {"folder", PathText(app.folder)}, {"process", OwnId()}, {"document", app.HasDocument() ? Json(app.ActiveDocument()->Name()) : Json()}, {"unsaved", app.Unsaved()}};
    if (app.git.IsRepository()) status["branch"] = app.git.State().branch, status["changedFiles"] = app.git.State().changes.size();
    const Editor* editor = app.CurrentEditor();
    const std::string* undo = editor ? editor->UndoLabel() : nullptr;
    status["undo"] = undo ? Json(*undo) : Json();
    status["hidden"] = app.host.IsHidden();
    if (app.leaving) status["asksThePerson"] = app.leaving->Question();
    if (const Release* release = app.releases.Found()) status["newRelease"] = {{"version", release->version}, {"news", release->news}};
    if (app.updates.HasNew()) status["newBuild"] = "The command app.restart opens it, with everything as it is now";
    if (Json tokens = app.chat.Tokens(); !tokens.empty()) status["agentTokens"] = std::move(tokens);
    if (Json keeps = app.chat.Keeps(); !keeps.empty()) status["keeps"] = std::move(keeps);
    status["log"] = app.NextMessage();
    return status;
}

std::optional<Json> Open(App& app, RemoteCall& call) {
    const std::string path = call.Get<std::string>("path", "");
    if (std::error_code problem; !std::filesystem::is_regular_file(app.Resolve(path), problem)) throw std::runtime_error("There is no file " + path + ". Paths start at the open folder");
    app.OpenText(app.Relative(app.Resolve(path).lexically_normal()), call.Get("line", 0));
    return Status(app);
}

std::optional<Json> Save(App& app, RemoteCall&) {
    for (size_t i = 0; i < app.documents.size(); ++i) // no dialog opens for a program: only the person says where a text without a file goes
        if (const std::shared_ptr<Editor> editor = app.documents[i].editor; editor && editor->IsDirty() && editor->CanSave() && !IsUntitled(app.documents[i].path)) editor->Save(app);
    std::vector<std::string> left = app.Unsaved(), withoutFile;
    std::ranges::copy_if(left, std::back_inserter(withoutFile), IsUntitled);
    std::erase_if(left, IsUntitled);
    if (!left.empty()) throw std::runtime_error(std::format("{} not saved: {}", Listed(left), app.log.empty() ? "" : app.log.back().text));
    Json status = Status(app);
    if (!withoutFile.empty()) status["withoutFile"] = std::move(withoutFile);
    return status;
}

std::optional<Json> ListCommands(App& app, RemoteCall&) {
    Json list = Json::array();
    for (const Command& command : Commands()) {
        Json each = {{"id", command.id}, {"title", command.title}};
        if (!IsAvailable(app, command)) each["available"] = false;
        if (command.checked) each["on"] = command.checked(app);
        list.push_back(std::move(each));
    }
    for (const PythonTool& tool : app.pythonTools.All(app)) list.push_back({{"id", tool.path}, {"title", tool.title}, {"detail", tool.detail}, {"on", app.pythonTools.IsRunning(tool.path)}});
    for (const Plugin& plugin : app.plugins.all)
        for (const PluginCommand& command : plugin.commands) list.push_back({{"id", command.id}, {"title", command.title}, {"detail", command.detail}, {"plugin", plugin.id}});
    for (const ModCommand& command : app.mods.Commands()) list.push_back({{"id", command.id}, {"title", command.title}, {"mod", command.mod}});
    return list;
}

/// Only the person allows a plugin to run, so nothing here starts one.
std::optional<Json> ListPlugins(App& app, RemoteCall&) {
    Json list = Json::array();
    for (const Plugin& plugin : app.plugins.all) {
        Json each = {{"id", plugin.id}, {"name", plugin.name}, {"version", plugin.version}, {"state", StateName(plugin)}, {"commands", Json::array()}, {"panels", Json::array()}};
        each["path"] = plugin.path;
        for (const PluginCommand& command : plugin.commands) each["commands"].push_back(command.id);
        for (const PluginPanel& panel : plugin.panels) each["panels"].push_back(panel.title);
        if (!plugin.permissions.empty()) each["permissions"] = plugin.permissions;
        if (!plugin.status.text.empty()) each["status"] = plugin.status.text;
        if (const std::string newer = app.plugins.NewerOf(plugin); !newer.empty()) each["newer"] = newer;
        if (!plugin.error.empty()) each["error"] = plugin.errorLine ? std::format("{}:{}: {}", plugin.errorPath, plugin.errorLine, plugin.error) : plugin.error;
        list.push_back(std::move(each));
    }
    return list;
}

/// An agent that has just written a mod asks for this, so the folders are read again first.
std::optional<Json> ListMods(App& app, RemoteCall& call) {
    if (!call.frames) app.mods.LookNow();
    if (call.frames < kSettled) return std::nullopt;
    Json list = Json::array();
    for (const Mod& mod : app.mods.all) {
        Json each = {{"name", mod.name}, {"path", mod.code}, {"state", StateName(mod)}, {"commands", Json::array()}, {"panels", Json::array()}};
        for (const ModCommand& command : app.mods.Commands())
            if (command.path == mod.path && !command.isPanel) each["commands"].push_back(command.id);
        for (const ModPanelState& panel : Mods::PanelsOf(mod)) each["panels"].push_back(panel.title);
        if (!mod.error.empty()) each["error"] = mod.errorLine ? std::format("{}:{}: {}", mod.errorPath, mod.errorLine, mod.error) : mod.error;
        if (mod.isOldVersion) each["runsVersionOfBefore"] = true;
        list.push_back(std::move(each));
    }
    return list;
}

/// Never starts one that the person did not allow, or that somebody turned off.
std::optional<Json> ManagePlugin(App& app, RemoteCall& call) {
    const std::string id = call.Get<std::string>("id", ""), what = call.Get<std::string>("do", "");
    Plugin* plugin = app.plugins.Find(id);
    if (!plugin) throw std::runtime_error("There is no plugin " + id + ". The operation plugins lists them");
    if (!call.frames) {
        if (what != "remove" && !plugin->isAllowed) throw std::runtime_error("Only the person allows a plugin to run, in the page of the plugins");
        if (what == "restart" && !plugin->enabled) throw std::runtime_error(id + " is off, and only the person turns it on, in the page of the plugins");
        if (what == "restart") app.plugins.Restart(app, *plugin);
        else if (what == "off") app.plugins.SetEnabled(app, *plugin, false);
        else if (what == "remove") return app.plugins.Remove(app, id), ListPlugins(app, call);
        else throw std::runtime_error("do has to be restart, off or remove");
    }
    if (plugin->state == PluginState::Starting && call.seconds < kLongestStart) return std::nullopt;
    return ListPlugins(app, call);
}

std::optional<Json> Run(App& app, RemoteCall& call) {
    const std::string id = call.Get<std::string>("id", "");
    if (!call.frames) {
        if (id == "app.upgrade") throw std::runtime_error("Only the person upgrades the editor, with the button Upgrade or the command in the palette");
        if (id == "git.push-all") throw std::runtime_error("The person runs this command. Use the tool push_all, which has its own permission");
        if (id == "agent.trust") throw std::runtime_error("Only the person says which folder they trust. They have this command in the palette");
        call.notes["log"] = app.NextMessage();
        const auto has = [&](const Plugin& plugin) { return std::ranges::contains(plugin.commands, id, &PluginCommand::id); };
        if (!FindCommand(id) && !app.pythonTools.Find(app, id) && !std::ranges::any_of(app.plugins.all, has) && !app.mods.HasCommand(id)) throw std::runtime_error("There is no command " + id + ". The operation commands lists them");
        if (!RunCommand(app, id)) throw std::runtime_error(id + " is not available now");
    }
    if (call.frames < kSettled) return std::nullopt;
    Json status = Status(app);
    status["messages"] = MessagesSince(app, call.notes["log"].get<long long>(), LogLevel::Info, 50);
    return status;
}

std::optional<Json> ReadLog(App& app, RemoteCall& call) {
    const std::string level = call.Get<std::string>("level", "info");
    const LogLevel lowest = level == "error" ? LogLevel::Error : level == "warning" ? LogLevel::Warning : LogLevel::Info;
    return Json{{"messages", MessagesSince(app, call.Get("since", 0LL), lowest, static_cast<size_t>(std::max(1, call.Get("limit", 50))))}, {"next", app.NextMessage()}};
}

std::optional<Json> ListFiles(App& app, RemoteCall& call) {
    if (!app.HasFolder()) throw std::runtime_error("No folder is open");
    if (!call.frames) app.ScanNow(); // a script may have just made one
    const std::vector<std::string>& files = GetFileList().Files(app);
    if (!call.frames || GetFileList().IsReading()) return std::nullopt;
    const std::string search = call.Get<std::string>("search", "");
    const auto limit = static_cast<size_t>(std::max(1, call.Get("limit", 500)));
    Json list = Json::array();
    size_t found = 0;
    for (const std::string& path : files)
        if (Matches(path, search) && ++found <= limit) list.push_back(path);
    return Json{{"found", found}, {"files", std::move(list)}};
}

std::optional<Json> Close(App& app, RemoteCall& call) {
    const std::vector<std::string> unsaved = app.Unsaved();
    if (!unsaved.empty() && !call.Get("discard", false)) throw std::runtime_error(Listed(unsaved) + " would lose changes. Save first, or pass discard");
    app.remote.CloseSoon();
    return Json{{"closing", true}};
}

} // namespace

std::vector<RemoteOperation> EditorOperations() {
    return {
        {"status", "What is open in the editor: folder, document, branch, unsaved files, and if there is a newer build of the editor. "
                   "agentTokens has what each conversation (main) and each of its agents used: in is new input with what went to the cache, cache is what was read again from it, out is what was written.", "{}", {}, RemoteEffect::Reads,
         [](App& app, RemoteCall&) -> std::optional<Json> { return Status(app); }},
        {"open", "Shows a file in the editor, at a line.", R"({"path": {"type": "string", "description": "From the open folder, such as src/main.cpp"}, "line": {"type": "integer"}})", {"path"}, RemoteEffect::Changes, Open},
        {"save", "Saves every unsaved file. A text without a file stays as it is, named in withoutFile: the person chooses its place.", "{}", {}, RemoteEffect::Changes, Save},
        {"close", "Closes the editor. Refuses when something is not saved.", R"({"discard": {"type": "boolean", "description": "Close also with files that are not saved"}})", {}, RemoteEffect::Changes, Close},
        {"commands", "Every command of the menus and shortcuts, with its id, the tools in Python and the commands of the plugins.", "{}", {}, RemoteEffect::Reads, ListCommands},
        {"command", "Runs one command by its id, such as edit.undo, side.search or app.restart, which opens a newer build of the editor with everything as it is now. Returns the state and the new messages of the log.",
         R"({"id": {"type": "string"}})", {"id"}, RemoteEffect::Changes, Run},
        {"plugins", "The plugins, of the open folder in .nexteditor/plugins and of the user: state, commands, panels and the error that stopped one. Each folder has a plugin.json. "
                    "One in the state 'waiting' runs only after the person allows it in the editor. Saving a file of one that runs starts it again.",
         "{}", {}, RemoteEffect::Reads, ListPlugins},
        {"plugin", "Starts a plugin again, turns it off, or takes it out, which moves its folder to the bin of the system. Only the person allows one to run or turns it on.",
         R"({"id": {"type": "string"}, "do": {"type": "string", "enum": ["restart", "off", "remove"]}})", {"id", "do"}, RemoteEffect::Changes, ManagePlugin},
        {"mods", "The mods: Python inside of the editor, which changes it while it runs. State, commands, panels, and the error with file and line. They are files .py, or folders with __init__.py, "
                 "in .nexteditor/mods of the open folder and in the folder of the user. Saving one puts its new version to use at once, and one with an error leaves the version of before running. "
                 "Ask for this after writing one. One of the folder in the state 'waiting' runs only after the person allows it in the editor.",
         "{}", {}, RemoteEffect::Reads, ListMods, !kHasMods},
        {"log", "Messages of the editor, of its plugins and of its tools. Pass the 'next' of the last answer as 'since' to get only the new ones.",
         R"({"since": {"type": "integer"}, "level": {"type": "string", "enum": ["info", "warning", "error"], "description": "The lowest level"}, "limit": {"type": "integer", "description": "The newest ones, 50 by default"}})",
         {}, RemoteEffect::Reads, ReadLog},
        {"files", "Files of the open folder, by their path from it. What git ignores is left out.",
         R"({"search": {"type": "string", "description": "Part of the path"}, "limit": {"type": "integer", "description": "500 by default"}})", {}, RemoteEffect::Reads, ListFiles},
    };
}

} // namespace next
