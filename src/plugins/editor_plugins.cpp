#include "plugins/editor_plugins.h"
#include "app/app.h"
#include "app/entry.h"
#include "mods/mods_page.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <utility>

namespace next {
namespace {

constexpr float kListWidth = 300;
constexpr float kRowHeight = 72;

struct Look {
    const char* text;
    const char* icon;
    ImU32 tint;
};

Look LookOf(const Plugin& plugin) {
    if (!plugin.isAllowed && plugin.state != PluginState::Failed) return {"Waits for you to allow it", icon::kShieldCheck, color::kGold};
    switch (plugin.state) {
    case PluginState::Running: return {"Running", icon::kCircleCheck, color::kGreen};
    case PluginState::Starting: return {"Starting", icon::kLoaderCircle, color::kBlue};
    case PluginState::Failed: return {"Stopped by an error", icon::kCircleAlert, color::kRed};
    default: return {"Off", icon::kPower, color::kFaint};
    }
}

/// One of the two columns. A width of 0 takes what is left.
void BeginPart(const char* name, float width) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kWideMargin)));
    ImGui::BeginChild(name, {width, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
}

/// Buttons of the chosen plugin. Returns true when the person wants to remove it.
bool DrawActions(App& app, Plugin& plugin) {
    if (!plugin.isAllowed) {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
        ImGui::TextWrapped("It would run on this computer with the same access as you, so look at its code first.");
        ImGui::PopStyleColor();
        DrawPermissions(plugin.permissions, plugin.given);
        if (TextButton(icon::kShieldCheck, "Allow and start", true)) app.plugins.SetEnabled(app, plugin, true);
        ImGui::SameLine();
    }
    if (TextButton(icon::kFileCode, "Open code")) app.OpenText(plugin.errorPath.empty() ? plugin.path : plugin.errorPath, plugin.errorLine);
    ImGui::SameLine();
    if (plugin.isAllowed) {
        if (TextButton(icon::kPower, plugin.enabled ? "Turn off" : "Turn on")) app.plugins.SetEnabled(app, plugin, !plugin.enabled);
        ImGui::SameLine();
        ImGui::BeginDisabled(!plugin.enabled);
        if (TextButton(icon::kRefreshCw, "Restart")) app.plugins.Restart(app, plugin);
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    return TextButton(icon::kTrash2, "Remove");
}

/// Where the plugin comes from, with the link when it is on GitHub.
void DrawOrigin(const App& app, const Plugin& plugin) {
    ReadOnlyField("Version", plugin.version.c_str());
    ReadOnlyField("For", plugin.place == PluginPlace::Folder ? "This folder" : "You, in every folder");
    if (IsRepository(plugin.source)) FieldLabel("From"), ImGui::TextLinkOpenURL(("github.com/" + plugin.source).c_str(), ("https://github.com/" + plugin.source).c_str());
    else if (!plugin.source.empty()) ReadOnlyField("From", plugin.source.c_str());
    FieldLabel("Folder");
    if (ImGui::TextLink(plugin.folder.c_str())) app.host.OpenFolder(app.Resolve(plugin.folder));
}

void DrawState(const Plugin& plugin) {
    const Look look = LookOf(plugin);
    FieldLabel("Now");
    Tinted(Labeled(look.icon, look.text).c_str(), look.tint);
    ReadOnlyField("Process", plugin.state == PluginState::Running ? std::to_string(plugin.process.Id()).c_str() : "None");
    if (plugin.error.empty()) return;
    ImGui::PushStyleColor(ImGuiCol_Text, color::kRed);
    ImGui::TextWrapped("%s", plugin.errorLine ? std::format("{}, line {}: {}", plugin.errorPath, plugin.errorLine, plugin.error).c_str() : plugin.error.c_str());
    ImGui::PopStyleColor();
    Muted("The editor went on without it. Correct the code and save, or restart it.");
}

void DrawAdditions(App& app, Plugin& plugin) {
    std::string chosen;
    for (const PluginCommand& command : plugin.commands) {
        if (TextButton(icon::kZap, command.title.c_str())) chosen = command.id;
        ImGui::SameLine();
        ClippedText(command.detail.c_str(), ImGui::GetContentRegionAvail().x, color::kMuted);
    }
    for (PluginPanel& panel : plugin.panels) Checkbox(("Panel: " + panel.title).c_str(), &panel.open);
    if (plugin.commands.empty() && plugin.panels.empty()) Muted(plugin.state == PluginState::Running ? "No commands and no panels" : "Nothing while it is not running");
    if (!chosen.empty()) app.plugins.RunCommand(app, chosen);
}

} // namespace

std::string PluginsEditor::State() const { return std::format("\"add\":\"{}\",\"addProblem\":{},\"new\":{},\"updateProblem\":{}", m_add.Step(), Quoted(m_add.Problem()), m_new.IsOpen(), Quoted(m_updateProblem)); }

void PluginsEditor::Draw(App& app) {
    if (!app.plugins.Find(m_selected) && !app.mods.Find(m_selected)) m_selected = !app.plugins.all.empty() ? app.plugins.all.front().id : !app.mods.all.empty() ? app.mods.all.front().path : "";
    if (!std::exchange(m_hasLooked, true)) app.plugins.LookForVersions();
    ReceiveUpdate(app);
    BeginPart("Plugins", Px(kListWidth));
    DrawList(app);
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    const ImVec2 edge = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(edge, {edge.x + 1, edge.y + ImGui::GetContentRegionAvail().y}, color::kLine);
    BeginPart("Plugin", 0);
    DrawDetails(app);
    ImGui::EndChild();
    m_add.Draw(app);
    m_new.Draw(app);
    DrawRemoval(app);
}

void PluginsEditor::DrawList(App& app) {
    SearchField("filter", "Search plugins", m_filter, -1);
    if (TextButton(icon::kPlus, "Add", true)) m_add.Open();
    Tooltip("From GitHub, a folder or a .zip");
    ImGui::SameLine();
    if (TextButton(icon::kFilePlus, "New plugin")) m_new.Open();
    if (std::ranges::any_of(app.plugins.all, [](const Plugin& plugin) { return plugin.isAllowed && IsRepository(plugin.source); })) {
        ImGui::SameLine();
        if (IconButton("versions", icon::kRefreshCw, "Look for new versions on GitHub", false, !app.plugins.IsLookingForVersions())) app.plugins.LookForVersions();
        if (app.plugins.IsLookingForVersions()) Muted("Looking for new versions");
        else if (!app.plugins.VersionProblem().empty()) SectionNote(("New versions: " + app.plugins.VersionProblem()).c_str());
    }
    ImGui::Spacing();
    if (app.HasFolder() && Section("In this folder")) DrawGroup(app, PluginPlace::Folder);
    if (Section("Yours")) DrawGroup(app, PluginPlace::User);
    if (kHasMods && Section("Mods")) DrawModRows(app, m_filter, m_selected);
}

void PluginsEditor::DrawGroup(App& app, PluginPlace place) {
    bool isEmpty = true;
    for (Plugin& plugin : app.plugins.all) {
        if (plugin.place != place || (!Matches(plugin.name, m_filter) && !Matches(plugin.description, m_filter))) continue;
        DrawRow(app, plugin);
        isEmpty = false;
    }
    if (isEmpty) SectionNote(m_filter.empty() ? "None yet" : "No plugin found");
    ImGui::Spacing();
}

void PluginsEditor::DrawRow(App& app, Plugin& plugin) {
    const float height = Px(kRowHeight), inner = Px(metric::kMargin), line = Px(metric::kLine + 2);
    ImGui::PushID(plugin.id.c_str());
    const ImVec2 from = ImGui::GetCursorPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::Selectable("##row", plugin.id == m_selected, 0, {0, height})) m_selected = plugin.id;
    const Look look = LookOf(plugin);
    ImGui::SetCursorPos({from.x + inner, from.y + inner});
    PushText(GetFonts().bold, metric::kText);
    ClippedText(Labeled(icon::kPuzzle, plugin.name).c_str(), width - Px(metric::kCheckbox) - 3 * inner, color::kText);
    ImGui::PopFont();
    ImGui::SetCursorPos({from.x + inner, from.y + inner + line});
    ClippedText(plugin.description.c_str(), width - 2 * inner, color::kMuted);
    ImGui::SetCursorPos({from.x + inner, from.y + inner + 2 * line});
    const std::string newer = app.plugins.NewerOf(plugin);
    ClippedText(Labeled(look.icon, newer.empty() ? look.text : std::format("{}, version {} is there", look.text, newer)).c_str(), width - 2 * inner, look.tint);
    ImGui::SetCursorPos({from.x + width - Px(metric::kCheckbox) - inner, from.y + inner - Px(2)});
    bool isOn = plugin.enabled;
    // Whoever has not allowed it yet reads first what that means, in the details.
    if (Checkbox("##enabled", &isOn)) plugin.isAllowed ? app.plugins.SetEnabled(app, plugin, isOn) : void(m_selected = plugin.id);
    Tooltip(!plugin.isAllowed ? "Look at it" : plugin.enabled ? "Turn off" : "Turn on");
    ImGui::SetCursorPos({from.x, from.y + height + Px(metric::kGap)});
    ImGui::Dummy({1, 0});
    ImGui::PopID();
}

void PluginsEditor::DrawDetails(App& app) {
    if (Mod* mod = app.mods.Find(m_selected)) return DrawModDetails(app, *mod);
    Plugin* plugin = app.plugins.Find(m_selected);
    if (!plugin) return EmptyState(icon::kPuzzle, "No plugins yet", "Add one, or make a new one");
    PushText(GetFonts().bold, metric::kHeading);
    ImGui::TextUnformatted(plugin->name.c_str());
    ImGui::PopFont();
    ImGui::TextWrapped("%s", plugin->description.c_str());
    ImGui::Spacing();
    DrawUpdate(app, *plugin);
    if (DrawActions(app, *plugin)) m_removing = plugin->id;
    ImGui::Spacing();
    if (Section("State")) DrawState(*plugin);
    if (Section("What it adds")) DrawAdditions(app, *plugin);
    if (plugin->isAllowed && !plugin->permissions.empty() && Section("What you gave it")) DrawPermissions(plugin->permissions, plugin->given);
    if (Section("Origin")) DrawOrigin(app, *plugin);
}

void PluginsEditor::BeginUpdate(const App& app, const Plugin& plugin) {
    m_updating = plugin.id;
    m_updateProblem.clear();
    m_download.Start([github = app.plugins.github, repository = plugin.source] { return github.Download(repository); });
}

void PluginsEditor::ReceiveUpdate(App& app) {
    std::optional<PluginDownload> download = m_download.Take();
    const Plugin* plugin = download ? app.plugins.Find(m_updating) : nullptr;
    if (!plugin) return;
    m_updateProblem = std::move(download->problem);
    if (!download->package) return;
    if (download->package->id != plugin->id) return void(m_updateProblem = std::format("github.com/{} has another plugin now, {}", plugin->source, download->package->id));
    if (AsksForMore(download->package->permissions, plugin->given)) return m_add.Review(std::move(*download->package));
    if (!app.plugins.Add(app, *download->package, plugin->place, true)) m_updateProblem = "It could not be written. The log says why";
}

void PluginsEditor::DrawUpdate(App& app, const Plugin& plugin) {
    constexpr size_t kLongestVersion = 24; // a stranger wrote it
    const std::string newer = app.plugins.NewerOf(plugin);
    const bool isOurs = m_updating == plugin.id;
    if (isOurs && m_download.IsWorking()) return Tinted(Labeled(icon::kLoaderCircle, "Getting the new version").c_str(), color::kBlue);
    if (isOurs && !m_updateProblem.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kRed);
        ImGui::TextWrapped("The update did not come: %s", m_updateProblem.c_str());
        ImGui::PopStyleColor();
    }
    if (newer.empty() || !plugin.isAllowed) return;
    ImGui::BeginDisabled(m_download.IsWorking());
    if (TextButton(icon::kDownload, newer.size() > kLongestVersion ? "Update" : ("Update to " + newer).c_str(), true)) BeginUpdate(app, plugin);
    ImGui::EndDisabled();
    Tooltip(std::format("From github.com/{}. The folder of now, with what it keeps there, goes to the Recycle Bin", plugin.source).c_str());
}

void PluginsEditor::DrawRemoval(App& app) {
    constexpr const char* kTitle = "Remove the plugin";
    const Plugin* plugin = app.plugins.Find(m_removing);
    if (!plugin) return m_removing.clear();
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(500), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("The folder of %s goes to %s: %s", plugin->name.c_str(), kSystemWords.bin, plugin->folder.c_str());
        ImGui::Spacing();
        bool isDone = ImGui::Shortcut(ImGuiKey_Escape);
        if (TextButton(icon::kTrash2, "Remove", true)) app.plugins.Remove(app, std::string(m_removing)), isDone = true;
        ImGui::SameLine();
        if (TextButton(icon::kX, "Keep it")) isDone = true;
        if (isDone) m_removing.clear(), ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace next
