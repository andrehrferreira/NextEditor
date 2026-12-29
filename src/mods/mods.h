#pragma once
#include "mods/mod_agents.h"
#include "mods/python_object.h"
#include "platform/places.h"
#include "plugins/plugins.h"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Mods run only on Windows for now. Elsewhere no file of them is read, and nothing on the screen offers them.
inline constexpr bool kHasMods = *kProgramEnding != 0;

class App;
struct ModVersion;
enum class ModPlace;

enum class ModState { Off, Running, Failed };

/// A file or a folder in Python that runs inside of the editor.
struct Mod {
    /// Name of its file or folder, without the ending.
    std::string name;
    PluginPlace place = PluginPlace::User;
    /// The file or folder, and the file that runs, as paths of documents.
    std::string path;
    std::string code;
    bool enabled = false;
    /// One of the open folder runs only after the person allowed it on this computer.
    bool isAllowed = false;
    /// Of its files, to see when they change.
    uint64_t filesVersion = 0;
    ModState state = ModState::Off;
    /// The first thing that went wrong since its files were read, with the place in a document. It can go on running with it.
    std::string error;
    std::string errorPath;
    int errorLine = 0;
    /// The files have an error, so what runs is the version of before.
    bool isOldVersion = false;
    /// What runs, null when nothing does.
    std::shared_ptr<ModVersion> version;
    /// The dictionary editor.state, which goes from one version to the next.
    PyRef memory;
    /// It has to be read, or taken out, at the start of the next frame.
    bool hasToLoad = false;
    /// It did not come back in time, so it leaves at the start of the next frame.
    bool isStuck = false;
};

/// In one word: waiting (for the permission), off, running or failed.
const char* StateName(const Mod& mod);

/// Something that the person or an agent can run.
struct ModCommand {
    std::string id;
    std::string title;
    /// Name and path of its mod.
    std::string mod;
    std::string path;
    /// Shows a panel or hides it.
    bool isPanel = false;
    /// It asked for a button on the board.
    bool isOnBoard = false;
};
struct ModPanelState {
    std::string title;
    /// Name of its tab, such as "mod:tools/My panel".
    std::string name;
    /// It has a window of its own over the others, and no tab.
    bool isFloating = false;
};
/// The title in the name of the tab of a panel.
std::string PanelTitle(std::string_view name);

/// Python that changes the editor while it runs. The mods live on the thread of the window and draw in every frame. Saving one
/// of its files puts the new version in the place of the old one.
class Mods {
public:
    Mods();
    ~Mods();
    /// Reads what the person allowed. Python starts later, and only when there is something to run.
    void Open(App& app);
    /// Loads what changed and tells the mods what happened. Call before the panels are drawn.
    void Update(App& app);
    /// Tells them that a frame begins, in which they draw over the window. It comes before their panels.
    void BeginDraw(App& app);
    /// Their panels that float. The others are tabs.
    void Draw(App& app);
    /// A panel in its tab, by the name of the tab.
    void DrawTab(App& app, std::string_view name);
    /// Goes on with the operations that take several frames. Call when everything is on the screen.
    void EndFrame(App& app);

    Mod* Find(std::string_view path);
    /// Commands of the mods, and one for each panel that shows it or hides it.
    std::vector<ModCommand> Commands() const;
    bool HasCommand(std::string_view id) const;
    bool RunCommand(App& app, std::string_view id);
    static std::vector<ModPanelState> PanelsOf(const Mod& mod);
    /// The person did not close it.
    bool IsOpen(const ModPanelState& panel) const;
    void ShowPanel(const ModPanelState& panel, bool isOpen);
    /// The same by the name of the tab. False when no mod that runs has this panel.
    bool ShowPanel(std::string_view name);

    void SetEnabled(App& app, Mod& mod, bool enabled);
    /// Reads all of them again in the next frame.
    void ReloadAll();
    /// Looks at the folders in the next frame, without waiting for its turn.
    void LookNow() { m_nextLook = 0; }
    /// A document was saved in the editor.
    void FileSaved(const std::string& path);
    /// Writes a small mod that works, and opens it.
    void Make(App& app);
    /// Shows the folder of the mods in the Explorer of Windows.
    void OpenFolder(App& app) const;
    /// Where the mods of the user are, or of the open folder when nothing is kept. Empty when there is neither.
    std::string Folder(const App& app) const;

    std::vector<Mod> all;
    ModAgents agents;

private:
    /// What is open now, to tell the mods when it changes.
    struct Seen;

    void Look(App& app);
    void Load(App& app, Mod& mod);
    void Unload(App& app, Mod& mod);
    /// Runs something of a mod. Returns false when it failed, after telling the person.
    bool Call(App& app, Mod& mod, const PyRef& function, const PyRef& arguments, ModPlace place);
    void Report(App& app, Mod& mod, const PyRef& error, bool tookTooLong);
    void Tell(App& app, std::string_view event, const PyRef& arguments, ModPlace place);
    void TellWhatChanged(App& app);
    /// It is on the screen, and not a tab behind another one.
    bool IsShown(const ModPanelState& panel) const;
    /// Gives each panel its tab, and takes out the tabs whose mod does not run.
    void PlacePanels(App& app);
    void DrawFloating(App& app, Mod& mod, size_t index);
    /// What the mod draws, in the window that is open now.
    void DrawPanel(App& app, Mod& mod, size_t index);
    void GiveColors();

    App* m_app = nullptr;
    PluginPermissions m_permissions;
    std::unique_ptr<Seen> m_seen;
    std::vector<std::string> m_saved;
    double m_nextLook = 0;
    bool m_isFirstLook = true;
    std::string m_pythonProblem;
};

} // namespace next
