#include "ui/bars.h"
#include "agent/model_menu.h"
#include "app/app.h"
#include "app/commands.h"
#include "app/entry.h"
#include "app/panels.h"
#include "code/editor_code.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/host.h"
#include "terminal/terminal.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr float kWindowButton = 46;
constexpr float kMenusFrom = 40;

/// Bar across the window. Each bar takes its height from the space left for the next ones.
bool BeginBar(const char* name, ImGuiDir side, float height, ImVec2 padding, ImGuiWindowFlags extra = 0) {
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavFocus;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kTitle);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
    const bool visible = ImGui::BeginViewportSideBar(name, ImGui::GetMainViewport(), side, height, kFlags | extra);
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor();
    return visible;
}

// ─── Menus ──────────────────────────────────────────────────────────────────

/// Menu of the title bar. Its name is as small as the bar and its entries are as large as any other menu.
bool BeginBarMenu(const char* name) {
    PushText(nullptr, metric::kSmallText);
    const bool isOpen = BeginMenuOf(name);
    ImGui::PopFont();
    return isOpen;
}

void Entries(App& app, std::initializer_list<const char*> ids) {
    for (const char* id : ids)
        if (*id) CommandMenuItem(app, id);
        else ImGui::Separator();
}

/// Scripts in Python of the folder. The one that is running is checked, and a click stops it.
void DrawPythonMenu(App& app) {
    const std::vector<PythonTool> tools = app.pythonTools.All(app); // a copy, because running one can read the folder again
    if (tools.empty()) return;
    ImGui::SeparatorText("Tools of this folder");
    for (const PythonTool& tool : tools) {
        const bool isRunning = app.pythonTools.IsRunning(tool.path);
        if (MenuEntry(tool.title.c_str(), icon::kSquareTerminal, isRunning ? "running, click to stop" : "", isRunning)) RunCommand(app, tool.path);
        if (!tool.detail.empty()) Tooltip(tool.detail.c_str());
    }
}

void DrawPluginMenu(App& app) {
    std::string chosen; // run after the loop, because a command can change the lists
    for (Plugin& plugin : app.plugins.all) {
        if (plugin.commands.empty() && plugin.panels.empty()) continue;
        ImGui::PushID(plugin.id.c_str());
        ImGui::SeparatorText(plugin.name.c_str());
        for (const PluginCommand& command : plugin.commands) {
            if (MenuEntry(command.title.c_str())) chosen = command.id;
            if (!command.detail.empty()) Tooltip(command.detail.c_str());
        }
        for (PluginPanel& panel : plugin.panels)
            if (MenuEntry((panel.title + "##panel").c_str(), nullptr, "panel", panel.open)) panel.open = !panel.open;
        ImGui::PopID();
    }
    if (!chosen.empty()) app.plugins.RunCommand(app, chosen);
}

void DrawRecentMenu(App& app) {
    if (!BeginMenuOf("Open Recent", !app.recent.empty())) return;
    for (const std::filesystem::path& folder : app.recent)
        if (MenuEntry(PathText(folder).c_str(), icon::kFolder)) app.OpenFolder(folder);
    ImGui::EndMenu();
}

void DrawMenus(App& app) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(2 * metric::kMargin) - Px(metric::kGap), ImGui::GetStyle().ItemSpacing.y));
    if (BeginBarMenu("File")) {
        Entries(app, {"file.open", "file.open-folder"});
        DrawRecentMenu(app);
        Entries(app, {"", "file.save", "file.save-all", "", "file.close", "file.reopen", "", "tools.settings", "", "app.restart", "file.exit"});
        ImGui::EndMenu();
    }
    if (BeginBarMenu("Edit")) {
        const Editor* editor = app.CurrentEditor();
        const std::string undo = editor && editor->UndoLabel() ? "Undo " + *editor->UndoLabel() : "Undo";
        const std::string redo = editor && editor->RedoLabel() ? "Redo " + *editor->RedoLabel() : "Redo";
        CommandMenuItem(app, "edit.undo", undo.c_str());
        CommandMenuItem(app, "edit.redo", redo.c_str());
        Entries(app, {"", "side.search"});
        ImGui::EndMenu();
    }
    if (BeginBarMenu("View")) {
        Entries(app, {"view.commands", "view.files", "", "side.files", "side.search", "side.changes", "side.pulls", "", "panel.problems", "panel.output", "panel.terminal", "", "view.side", "view.bottom", "tools.agent", "", "view.split-right", "view.split-down", "view.close-group", "", "view.zoom-in", "view.zoom-out", "view.zoom-reset"});
        ImGui::EndMenu();
    }
    if (BeginBarMenu("Terminal")) {
        CommandMenuItem(app, "terminal.new", "New Terminal");
        CommandMenuItem(app, "terminal.split", "Split Terminal");
        if (BeginMenuOf("New Terminal With")) {
            DrawShellEntries(app);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        CommandMenuItem(app, "panel.terminal", "Show or Hide Terminal");
        CommandMenuItem(app, "view.bottom");
        ImGui::Separator();
        if (MenuEntry("Find...", icon::kSearch, "Ctrl+F", false, HasTerminal())) RunCommand(app, "terminal.find"); // only the shell has these keys
        CommandMenuItem(app, "terminal.clear", "Clear Terminal");
        CommandMenuItem(app, "terminal.kill", "Kill Terminal");
        ImGui::EndMenu();
    }
    if (BeginBarMenu("Agent")) {
        Entries(app, {"agent.focus", "agent.new", "agent.mention", "agent.fix"});
        ImGui::EndMenu();
    }
    if (BeginBarMenu("Tools")) {
        Entries(app, {"tools.plugins", "tools.learning", "tools.settings", "tools.reports"});
        DrawPythonMenu(app);
        DrawPluginMenu(app);
        ImGui::EndMenu();
    }
    ImGui::PopStyleVar();
}

// ─── Title bar ──────────────────────────────────────────────────────────────

/// Search in the middle of the title, or in what the menus leave free. Returns the part of the bar that it takes.
CaptionSpan DrawSearchBox(App& app, float height, float from, float to) {
    const float width = std::min(Px(600), to - from), boxHeight = Px(metric::kAction);
    const float x = std::clamp((ImGui::GetWindowWidth() - width) * 0.5f, from, std::max(from, to - width));
    if (width < Px(120)) return {0, 0};
    ImGui::SetCursorPos({x, (height - boxHeight) * 0.5f});
    const bool pressed = ImGui::InvisibleButton("##search", {width, boxHeight});
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(a, b, ImGui::IsItemHovered() ? color::kStrip : color::kPanel, Px(metric::kCorner));
    draw->AddRect(a, b, color::kEdge, Px(metric::kCorner));
    const std::string label = Labeled(icon::kSearch, app.ProjectName());
    const ImVec2 size = ImGui::CalcTextSize(label.c_str());
    draw->AddText({(a.x + b.x - size.x) * 0.5f, (a.y + b.y - size.y) * 0.5f}, color::kMuted, label.c_str());
    Tooltip(TitleWithKeys("view.files").c_str());
    if (pressed) app.openPalette = "";
    return {x, x + width};
}

void DrawWindowButtons(Host& host, float height) {
    const float width = Px(kWindowButton);
    ImGui::SetCursorPos({ImGui::GetWindowWidth() - width * 3, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    if (ImGui::Button(icon::kMinus, {width, height})) host.Minimize();
    ImGui::SameLine();
    if (ImGui::Button(host.IsMaximized() ? icon::kCopy : icon::kSquare, {width, height})) host.ToggleMaximize();
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(196, 43, 28, 255));
    if (ImGui::Button(icon::kX, {width, height})) host.RequestClose();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

} // namespace

void DrawTitleBar(App& app) {
    const float height = Px(metric::kTitleBar);
    PushText(nullptr, metric::kSmallText);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(metric::kMargin), (height - ImGui::GetFontSize()) * 0.5f)); // sets the height of the menu bar
    if (BeginBar("##title", ImGuiDir_Up, height, {0, 0}, ImGuiWindowFlags_MenuBar) && ImGui::BeginMenuBar()) {
        const ImVec2 origin = ImGui::GetWindowPos();
        const float side = Px(18), left = Px(12), top = (height - side) * 0.5f;
        if (const Picture* logo = app.host.Load(app.ProgramFile("assets/icon.png")))
            ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(logo->view), {origin.x + left, origin.y + top}, {origin.x + left + side, origin.y + top + side});
        ImGui::SetCursorPosX(Px(kMenusFrom));
        const float menusFrom = ImGui::GetCursorPosX();
        DrawMenus(app);
        const float menusTo = ImGui::GetCursorPosX();

        const float width = ImGui::GetWindowWidth(), toggles = width - Px(kWindowButton) * 3 - Px(kCommandWidth) * 3 - Px(metric::kGap);
        const CaptionSpan search = DrawSearchBox(app, height, menusTo + Px(20), toggles - Px(20));
        DrawCommandRow(app, {"view.side", "view.bottom", "tools.agent"}, {toggles, 0}, height);
        DrawWindowButtons(app.host, height);

        if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) app.host.SetCaption(height, {{0, width}});
        else app.host.SetCaption(height, {{menusFrom, menusTo}, search, {toggles, width}});
        ImGui::EndMenuBar();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopFont();
}

// ─── Status bar ─────────────────────────────────────────────────────────────

namespace {

/// Text that is also a button, as everything in the status bar.
bool StatusButton(const char* id, const std::string& text, const std::string& tooltip) {
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    const bool pressed = ImGui::Button((text + "##" + id).c_str());
    ImGui::PopStyleColor();
    Tooltip(tooltip.c_str());
    ImGui::SameLine(0, Px(2));
    return pressed;
}

size_t CountProblems(const App& app) {
    size_t count = 0;
    for (const Document& document : app.documents)
        if (const CodeEditor* code = dynamic_cast<const CodeEditor*>(document.editor.get())) count += code->Problems().size();
    return count;
}

/// "55% used", or when it can be used again.
std::string RoomOf(const Account& account) {
    if (account.state == Account::State::Out) return "not logged in";
    if (const int64_t until = account.FullUntil(Now())) return "full until " + ClockText(until);
    const AccountLimit* fullest = account.Fullest(Now());
    return fullest ? std::format("{:.0f}% used", fullest->used * 100) : "";
}

std::string AccountTip(const Account& account) {
    std::string tip = "Account of Claude Code in this project: " + account.name;
    if (!account.detail.empty()) tip += "\n" + account.detail;
    for (const AccountLimit& limit : account.limits) {
        const bool isOver = limit.returns && limit.returns <= Now();
        tip += std::format("\n{}: {:.0f}% used", LimitName(limit.kind), isOver ? 0.0 : std::clamp(limit.used, 0.0, 1.0) * 100);
        if (limit.returns && !isOver) tip += ", starts again " + ClockText(limit.returns);
    }
    if (account.isAskingUsage) tip += "\nAsking for the limits...";
    else if (account.limitsRead) tip += Now() - account.limitsRead < 60 ? "\nRead now" : "\nRead " + AgoText(account.limitsRead) + " ago";
    return tip + "\n\nClick to go on with another account";
}

/// The account of the project of this window, as "Claude: work · Team · 55%", and a menu to change it.
void DrawAccountStatus(App& app) {
    Assistant& assistant = app.chat;
    if (assistant.shared.program.empty()) return;
    Accounts& accounts = assistant.shared.accounts;
    const Account& used = assistant.Shown();
    const Conversation& tab = assistant.Active();
    const bool isOther = tab.HasOtherModel();
    const AccountLimit* fullest = used.Fullest(Now());
    const bool warns = used.state == Account::State::Out || used.FullUntil(Now()) || (fullest && fullest->used >= 0.9);
    if (warns) ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
    const bool opens = isOther ? StatusButton("account", Labeled(icon::kSparkles, OtherModelText(tab)), OtherModelTip(assistant, tab)) : StatusButton("account", Labeled(icon::kUser, "Claude: " + StatusText(used)), AccountTip(used));
    NameItem("Account in use");
    if (warns) ImGui::PopStyleColor();
    if (opens) {
        ImGui::OpenPopup("##status-account");
        for (const auto& each : accounts.All())
            if (each->state == Account::State::Unknown) accounts.AskStatus(*each);
    }
    if (!BeginMenuPopup("##status-account")) return;
    ImGui::SeparatorText("Go on with");
    const Account* chosen = nullptr;
    for (const auto& account : accounts.All()) {
        ImGui::PushID(account.get());
        if (!account->service.empty()) {
            ImGui::PopID();
            continue; // its models are below
        }
        const bool isUsed = account.get() == &used, isAccountOut = account->state == Account::State::Out;
        if (MenuEntry(account->name.c_str(), isUsed ? icon::kCheck : icon::kUser, RoomOf(*account).c_str(), false, !isAccountOut) && !isUsed) chosen = account.get();
        if (!account->detail.empty()) Tooltip(account->detail.c_str());
        ImGui::PopID();
    }
    static std::string typed;
    DrawOtherModels(app, assistant, typed);
    ImGui::Separator();
    const bool showsAll = MenuEntry("Accounts and limits...", icon::kUsers);
    ImGui::EndPopup();
    if (chosen) assistant.UseAccount(app, *chosen, false);
    if (showsAll) assistant.ShowAccounts(app);
}

} // namespace

/// The text, or as much of it as fits with three points after it.
std::string Narrowed(const std::string& text, float widest) {
    if (ImGui::CalcTextSize(text.c_str()).x <= widest) return text;
    const char* end = nullptr;
    ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize(), widest - ImGui::CalcTextSize("...").x, 0, text.c_str(), nullptr, &end);
    return text.substr(0, static_cast<size_t>(end - text.c_str())) + "...";
}

/// What the plugins wrote. The name of the plugin comes first in the tooltip, so that none of them passes for the editor.
void DrawPluginStatus(App& app, float room) {
    constexpr float kWidest = 180;
    for (Plugin& plugin : app.plugins.all) {
        if (plugin.state != PluginState::Running || plugin.status.text.empty()) continue;
        const std::string whole = Labeled(icon::kPuzzle, plugin.status.text.substr(0, plugin.status.text.find("##"))); // the rest would not be shown
        const std::string text = Narrowed(whole, Px(kWidest));
        if (ImGui::GetContentRegionAvail().x - room < ImGui::CalcTextSize(text.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x) return;
        ImGui::PushID(plugin.id.c_str());
        const bool isPressed = StatusButton("status", text, std::format("{}: {}", plugin.name, plugin.status.detail.empty() ? plugin.status.text : plugin.status.detail));
        ImGui::PopID();
        if (isPressed) app.plugins.PressStatus(plugin);
    }
}

void DrawStatusBar(App& app) {
    const float height = Px(metric::kStatusBar), row = Px(metric::kRow);
    if (BeginBar("##status", ImGuiDir_Down, height, {Px(metric::kMargin), 0})) {
        PushText(nullptr, metric::kSmallText);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(6), (row - ImGui::GetFontSize()) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
        ImGui::SetCursorPosY((height - Px(2) - row) * 0.5f);
        if (app.git.IsRepository()) {
            const GitState& git = app.git.State();
            std::string text = Labeled(icon::kGitBranch, git.branch + (git.changes.empty() ? "" : "*"));
            if (git.ahead || git.behind) text += std::format("  {}\u2193 {}\u2191", git.behind, git.ahead);
            if (StatusButton("branch", text, git.changes.empty() ? "No changes" : std::format("{} changed files", git.changes.size()))) app.ToggleSide(SideView::Changes);
        }
        if (const size_t fresh = app.pulls.NewCount(); !app.pulls.Chosen().empty() && StatusButton("pulls", fresh ? Labeled(icon::kGitPullRequest, std::to_string(fresh)) : icon::kGitPullRequest, fresh ? Counted(fresh, "new pull request") : "No new pull request")) app.ToggleSide(SideView::Pulls);
        if (const int64_t until = app.ssh.Expires()) {
            if (StatusButton("ssh", Labeled(icon::kLockKeyholeOpen, "SSH " + ClockText(until)), "SSH key unlocked for git until " + ClockText(until) + ". Click to lock it")) RunCommand(app, "ssh.lock");
        } else if (app.ssh.IsOpen() && StatusButton("ssh", icon::kLockKeyhole, "SSH keys locked: git asks for the passphrase. Click to unlock one")) RunCommand(app, "ssh.unlock");
        if (StatusButton("problems", Labeled(icon::kCircleX, std::to_string(CountProblems(app))), TitleWithKeys("panel.problems"))) RunCommand(app, "panel.problems");
        DrawAccountStatus(app);
        if (const std::string& used = GetAgentCeiling().Text(); !used.empty()) {
            const bool opens = StatusButton("agent-cpu", used, std::string("What the agents of all the windows use of the processors of this computer, with the programs that they start") + kSystemWords.agentLimit);
            NameItem(used);
            if (opens && *kSystemWords.agentLimit) RunCommand(app, "tools.settings");
        }
        if (app.link.Now() == HostLink::State::Stopped) {
            const bool starts = StatusButton("host", Labeled(icon::kTriangleAlert, "Host stopped"), app.link.Problem() + ". The assistant and the AI services wait for it. Click to start it again");
            NameItem("Host stopped");
            if (starts) app.link.StartAgain();
        }
        if (const int programs = app.remote.Clients())
            StatusButton("programs", Labeled(icon::kPlug, programs == 1 ? "1 program" : std::format("{} programs", programs)), "Scripts and agents that can control this editor now");
        if (app.updates.HasNew()) {
            ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
            if (StatusButton("update", Labeled(icon::kRotateCcw, "Restart to update"), "There is a new build of the editor. Everything that is open comes back")) RunCommand(app, "app.restart");
            ImGui::PopStyleColor();
        }
        const std::string status = app.CurrentEditor() ? app.CurrentEditor()->Status() : "";
        DrawPluginStatus(app, ImGui::CalcTextSize(status.c_str()).x + Px(6));
        ImGui::AlignTextToFramePadding();
        AlignRight(ImGui::CalcTextSize(status.c_str()).x + Px(6));
        ImGui::TextUnformatted(status.c_str());
        NameItem(status);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::PopFont();
    }
    ImGui::End();
}

// ─── Start page ─────────────────────────────────────────────────────────────

void DrawStartPage(App& app) {
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const float width = std::min(Px(420), area.x - Px(32));
    if (width < Px(120)) return;
    ImGui::SetCursorPos({(area.x - width) * 0.5f, std::max(Px(24), area.y * 0.16f)});
    ImGui::BeginChild("##start", {width, 0});
    if (const Picture* logo = app.host.Load(app.ProgramFile("assets/icon.png"))) {
        const float side = Px(96);
        ImGui::SetCursorPosX((width - side) * 0.5f);
        ImGui::Image(reinterpret_cast<ImTextureID>(logo->view), {side, side});
        ImGui::Dummy({0, Px(16)});
    }
    constexpr const char* kCommands[] = {"view.commands", "view.files", "file.open-folder", "panel.terminal", "agent.focus"};
    for (const char* id : kCommands) {
        const Command* command = FindCommand(id);
        const std::string keys = KeysText(*command);
        const ImVec2 from = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable((std::string("##") + id).c_str(), false, 0, {0, Px(metric::kRow)})) RunCommand(app, id);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float y = from.y + (Px(metric::kRow) - ImGui::GetFontSize()) * 0.5f;
        draw->AddText({from.x + Px(metric::kMargin), y}, color::kText, Labeled(command->icon, command->title).c_str());
        draw->AddText({from.x + width - ImGui::CalcTextSize(keys.c_str()).x - Px(metric::kMargin), y}, color::kMuted, keys.c_str());
    }
    if (!app.recent.empty()) {
        ImGui::Dummy({0, Px(16)});
        Muted("Recent");
        for (const std::filesystem::path& folder : app.recent) {
            if (folder == app.folder) continue;
            const std::string path = PathText(folder);
            const ImVec2 from = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable(("##" + path).c_str(), false, 0, {0, Px(metric::kRow)})) app.OpenFolder(folder);
            const std::string name = Labeled(icon::kFolder, PathText(folder.filename()));
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float y = from.y + (Px(metric::kRow) - ImGui::GetFontSize()) * 0.5f;
            draw->AddText({from.x + Px(metric::kMargin), y}, color::kText, name.c_str());
            draw->AddText({from.x + Px(2 * metric::kMargin) + ImGui::CalcTextSize(name.c_str()).x, y}, color::kFaint, PathText(folder.parent_path()).c_str());
        }
    }
    ImGui::EndChild();
}

} // namespace next
