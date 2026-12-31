#pragma once
#include "app/editor_events.h"
#include "platform/later.h"
#include "platform/process.h"
#include "plugins/plugin_files.h"
#include "plugins/plugin_source.h"
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace next {

class App;

/// Text that a plugin has in the status bar.
struct PluginStatus {
    std::string text;
    std::string detail;
    /// A click calls a function of the plugin.
    bool canPress = false;
};

struct PluginCommand {
    std::string id;
    std::string title;
    std::string detail;
};

/// One control that a plugin asked for. The editor draws it.
struct PluginWidget {
    std::string kind;
    std::string label;
    std::string text;
    float value = 0, minimum = 0, maximum = 1;
};

struct PluginPanel {
    std::string title;
    bool open = false;
    std::vector<PluginWidget> widgets;
    std::vector<PluginWidget> arriving;
    std::map<int, float> values;
    bool waiting = false;
    /// The button that was pressed, from 1, until the plugin is asked.
    int pressed = 0;
    /// When the plugin has to draw it again. It does so now and then, to follow what is open.
    double nextDraw = 0;
};

enum class PluginState { Off, Starting, Running, Failed };

/// Where a plugin is: in the open folder, for everyone who works on it, or of the user, for every folder of this computer.
enum class PluginPlace { Folder, User };

/// A plugin in Python. Each one runs in its own process, adds commands and panels, and asks the editor for everything else.
struct Plugin {
    std::string id;
    PluginPlace place = PluginPlace::Folder;
    /// Its folder, and in it the file that runs, as paths of documents: from the open folder, or whole for one of the user.
    std::string folder;
    std::string path;
    std::string name;
    std::string description;
    std::string version;
    std::string source;
    /// Names of kPluginPermissions: what it asks for, and what the person gave it.
    std::vector<std::string> permissions;
    std::vector<std::string> given;
    bool enabled = false;
    /// The person let it run on this computer, with all that it asks for. It is asked for each plugin.
    bool isAllowed = false;
    /// Of its files, to see when they change.
    uint64_t filesVersion = 0;
    PluginState state = PluginState::Off;
    std::string error;
    /// Document with the error.
    std::string errorPath;
    int errorLine = 0;
    std::vector<PluginCommand> commands;
    std::vector<PluginPanel> panels;
    PluginStatus status;
    /// Names of the events that it wants, and what happened that it was not told yet: it is told one thing at a time.
    std::vector<std::string> listens;
    std::vector<EditorEvent> untold;
    ChildProcess process;
    /// The process of before, which was told that it ends, and when it is ended if it does not do so.
    ChildProcess leaving;
    double leavesUntil = 0;
    /// Lines of it that were read, but not looked at yet.
    std::deque<std::string> said;
    /// Seconds without an answer to something that was asked, -1 when nothing was.
    float waiting = -1;
    /// How many answers it owes.
    int asked = 0;
    /// It waits for the editor, so its own time does not count.
    bool isCalling = false;
};

/// In one word: waiting (for the permission), off, starting, running or failed.
const char* StateName(const Plugin& plugin);
/// If somebody asks for something that was not given.
bool AsksForMore(const std::vector<std::string>& asked, const std::vector<std::string>& given);
/// Asks where a new plugin goes. Without an open folder it is always the user.
void ChoosePluginPlace(const App& app, PluginPlace& place);

class Plugins {
public:
    /// Finds the plugins of the open folder and of the user, and starts those that the person allowed on this computer.
    void OpenProject(App& app);
    /// Takes a plugin out. Its folder goes to the Recycle Bin.
    void Remove(App& app, const std::string& id);
    /// Installs a package that the person confirmed, with all that it asks for. One with the same id is replaced where it is,
    /// and an update leaves one off that was off. Returns false when it cannot be written.
    bool Add(App& app, const PluginPackage& package, PluginPlace place, bool isUpdate = false);
    /// Asks GitHub for the versions of the plugins that came from there and that the person allowed. Never by itself.
    void LookForVersions();
    bool IsLookingForVersions() const { return m_looking.IsWorking(); }
    /// The version on GitHub when it comes after the one that is here. Empty when there is none, or nobody looked.
    std::string NewerOf(const Plugin& plugin) const;
    /// Why the versions could not be read.
    const std::string& VersionProblem() const { return m_newest.problem; }
    /// Makes a plugin from the template, and opens its code. Returns why it was not made.
    std::string Make(App& app, const std::string& name, PluginPlace place);
    /// Folder that a plugin has or would get.
    std::string FolderOf(const App& app, const std::string& id, PluginPlace place) const;
    Plugin* Find(std::string_view id);
    const Plugin* Find(std::string_view id) const { return const_cast<Plugins*>(this)->Find(id); }
    void Update(App& app, float seconds);
    void SetEnabled(App& app, Plugin& plugin, bool enabled);
    /// Starts it again, with the files as they were saved.
    void Restart(App& app, Plugin& plugin);
    /// Starts the plugin of a file that was saved again, if there is one.
    void FileSaved(App& app, const std::string& path);
    bool RunCommand(App& app, std::string_view id);
    /// Calls the function behind the text of a plugin in the status bar.
    void PressStatus(Plugin& plugin);
    /// The panels of all plugins that are open.
    void DrawPanels(App& app);

    std::vector<Plugin> all;
    GitHub github;

private:
    /// Follows the folders of the plugins, which the person, git and other programs change.
    void Look(App& app);
    void Follow(App& app, const PluginFolder& folder, PluginPlace place);
    void Allow(App& app, const Plugin& plugin, std::optional<bool> isOn);
    /// Starts the process of one that was made ready for it.
    void Begin(App& app, Plugin& plugin);
    /// Ends the process. One that listens to "unload" has a moment to do its last things.
    void End(Plugin& plugin);
    /// Reads the last words of a process that ends. Returns true while it is there.
    bool IsLeaving(App& app, Plugin& plugin);
    /// Asks for something, which has to be answered in time.
    void Ask(Plugin& plugin, const std::vector<std::string>& fields);
    /// Reads what it says, for a moment.
    void Hear(App& app, Plugin& plugin);
    /// Tells the plugins what happened in the editor.
    void TellEvents(App& app);
    void Draw(Plugin& plugin, PluginPanel& panel);
    void Receive(App& app, Plugin& plugin, const std::vector<std::string>& fields);
    /// Ends it and takes back what it added.
    void Stop(Plugin& plugin);
    /// Ends it because of an error. `file` is where the error is, from the folder of the plugin.
    void Fail(App& app, Plugin& plugin, std::string message, const std::string& file = {}, int line = 0);
    void AskToDraw(Plugin& plugin, PluginPanel& panel);

    PluginPermissions m_permissions;
    Later<NewestPlugins> m_looking;
    NewestPlugins m_newest;
    EditorEvents m_events;
    double m_nextLook = 0;
    /// Folders whose id is taken, which the person was told about.
    std::vector<std::string> m_doubled;
};

} // namespace next
