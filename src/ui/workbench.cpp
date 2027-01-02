#include "agent/logo.h"
#include "agent/own_agents.h"
#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "code/editor_preview.h"
#include "platform/files.h"
#include "platform/host.h"
#include "pulls/pulls_screen.h"
#include "settings/settings.h"
#include "team_page/assets.h"
#include "terminal/container_ports.h"
#include "ui/bars.h"
#include "ui/file_icons.h"
#include "ui/file_work.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/replace_work.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <utility>

namespace next {
namespace {

constexpr float kGap = metric::kGap;
constexpr float kNarrowestSide = 170, kNarrowestCenter = 260, kNarrowestGroup = 120, kLowestPanel = 90, kLowestDocument = 120;

/// A rounded block of the workbench, by its place from the corner of the window.
bool BeginBlock(const char* id, ImVec2 place, ImVec2 size) {
    ImGui::SetCursorPos(place);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kPanel);
    ImGui::PushStyleColor(ImGuiCol_Border, color::kEdge);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kLargeCorner));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(1, 1));
    const bool isVisible = ImGui::BeginChild(id, size, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    return isVisible;
}

/// The space between two blocks, which the mouse moves. `value` grows to the right or down, or the other way with `sign` -1.
void DrawSplitter(const char* id, ImVec2 place, ImVec2 size, float& value, float sign, float lowest, float highest) {
    const bool isUpright = size.x < size.y;
    ImGui::SetCursorPos(place);
    ImGui::InvisibleButton(id, {std::max(size.x, 1.0f), std::max(size.y, 1.0f)});
    const bool isActive = ImGui::IsItemActive();
    if (ImGui::IsItemHovered() || isActive) {
        ImGui::SetMouseCursor(isUpright ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), color::kSelection, Px(2));
    }
    const float moved = isUpright ? ImGui::GetIO().MouseDelta.x : ImGui::GetIO().MouseDelta.y;
    if (isActive && moved != 0) value = std::clamp(value + sign * moved / Px(1), lowest, std::max(lowest, highest));
}

// ─── Bar of activities ──────────────────────────────────────────────────────

/// Large icon with an optional count over it.
bool ActivityButton(const char* id, const char* image, const char* tooltip, bool isActive, size_t count = 0, bool isBad = false) {
    const float side = Px(metric::kActivityButton);
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - side) * 0.5f);
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_Button, isActive ? color::kSelection : IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_Text, isActive ? color::kAccent : color::kFaint);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, Px(metric::kCorner));
    PushText(nullptr, metric::kText * metric::kActivityIcon / metric::kIcon);
    const bool pressed = ImGui::Button(image, {side, side});
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    Tooltip(tooltip);
    if (count > 0) {
        const std::string text = count > 99 ? "99+" : std::to_string(count);
        NameItem(std::format("{}: {}", tooltip, text));
        const ImVec2 corner = ImGui::GetItemRectMax();
        PushText(GetFonts().bold, metric::kBadgeText);
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const ImVec2 to(corner.x + Px(1), corner.y + Px(1)), from(to.x - std::max(size.x + Px(8), Px(16)), to.y - Px(16));
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(from, to, isBad ? color::kRed : color::kBlue, Px(8));
        draw->AddText({(from.x + to.x - size.x) * 0.5f, (from.y + to.y - size.y) * 0.5f}, color::kBackground, text.c_str());
        ImGui::PopFont();
    }
    ImGui::PopID();
    return pressed;
}

/// Opens the window of something that works by itself, with a green dot while it is on.
bool SwitchButton(const char* id, const char* image, bool isOn) {
    const bool pressed = ActivityButton(id, image, std::format("{}\n{}", TitleWithKeys(id), isOn ? "On" : "Off").c_str(), false);
    if (!isOn) return pressed;
    const ImVec2 corner = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddCircleFilled({corner.x - Px(7), corner.y - Px(7)}, Px(4), color::kGreen);
    return pressed;
}

void DrawActivityBar(App& app) {
    const auto side = [&](const char* id, const char* image, SideView view, size_t count = 0) {
        if (ActivityButton(id, image, TitleWithKeys(id).c_str(), app.panels.side && app.panels.view == view, count)) app.ToggleSide(view);
    };
    const std::string document = app.HasDocument() ? app.ActiveDocument()->file : ""; // a copy: the buttons can open another document
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, Px(metric::kActivityGap)));
    ImGui::SetCursorPosY(Px(metric::kGap + 1));
    side("side.files", icon::kFiles, SideView::Files);
    side("side.search", icon::kSearch, SideView::Search);
    side("side.changes", icon::kGitBranch, SideView::Changes, app.git.State().changes.size());
    side("side.pulls", icon::kGitPullRequest, SideView::Pulls, app.pulls.NewCount());
    if (GetSettings().On("team.enabled")) side("side.assets", icon::kPackage, SideView::Assets, app.assets.Waiting());
    if (ActivityButton("tools.plugins", icon::kPuzzle, TitleWithKeys("tools.plugins").c_str(), document == "Plugins")) RunCommand(app, "tools.plugins");
    if (ActivityButton("tools.learning", icon::kLightbulb, TitleWithKeys("tools.learning").c_str(), document == "Learning")) RunCommand(app, "tools.learning");
    if (ActivityButton("tools.agent", icon::kBot, TitleWithKeys("tools.agent").c_str(), app.chat.IsSeen())) RunCommand(app, "tools.agent");
    const size_t stuck = Board::Stuck(app).size();
    if (GetSettings().On("agent.board") && ActivityButton("tools.board", icon::kListTodo, TitleWithKeys("tools.board").c_str(), document == kBoardDocument, app.board.Waiting(app) + stuck, stuck > 0)) RunCommand(app, "tools.board");
    if (ActivityButton("panel.terminal", icon::kSquareTerminal, TitleWithKeys("panel.terminal").c_str(), IsInFront(app, BottomTab::Terminal))) RunCommand(app, "panel.terminal");
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - Px(3 * metric::kActivityButton + 2 * metric::kActivityGap + metric::kGap + 1)));
    const bool hasHost = GetSettings().On("host.enabled");
    if (SwitchButton("phone.connect", icon::kSmartphone, hasHost && GetSettings().On("phone.enabled"))) RunCommand(app, "phone.connect");
    if (SwitchButton("bots.open", icon::kZap, hasHost && GetSettings().On("bots.enabled"))) RunCommand(app, "bots.open");
    if (ActivityButton("tools.settings", icon::kSettings, TitleWithKeys("tools.settings").c_str(), document == "Settings")) RunCommand(app, "tools.settings");
    ImGui::PopStyleVar();
}

// ─── Tabs ───────────────────────────────────────────────────────────────────

/// Where a group was drawn in this frame, for a tab that is dropped on it.
struct GroupPlace {
    int group = 0;
    /// The window of ImGui that it is in, which is the workbench or one with tabs that left it.
    ImGuiWindow* root = nullptr;
    ImRect whole;
    ImRect strip;
};

/// Where a tab was drawn in this frame.
struct TabPlace {
    size_t index = 0;
    ImRect rect;
};

/// What the groups saw in this frame, used after all of them are drawn.
struct GroupFrame {
    std::vector<GroupPlace> groups;
    std::vector<TabPlace> tabs;
    /// The group that the mouse pressed on.
    int focus = 0;
    /// Groups drawn so far, which gives each one the name of its block.
    int count = 0;
    /// The row of the tabs that is being drawn has other titles or another width than before, so its front tab comes back in sight.
    bool showsFront = false;
    /// Between the things of a menu, which the row of the tabs itself does without.
    ImVec2 spacing;
};

/// Name of the tab that the mouse is dragging, and the group that it comes from. It lives from one frame to the next.
std::string g_dragged;
int g_draggedFrom = 0;

/// The window of the active group in this frame, and the window of Windows that had the keyboard before, with the active group then.
ImGuiViewport* g_front = nullptr;
ImGuiID g_focused = 0;
int g_activeBefore = 0;

/// What a click on the tabs of a group asked for, done after all of them are drawn.
struct TabRequest {
    std::optional<size_t> close;
    std::optional<std::pair<size_t, size_t>> swap;
    bool closesOthers = false;
    std::optional<std::pair<size_t, Side>> split;
    /// The tab goes to a window of its own, or from there to the main one.
    std::optional<size_t> toNewWindow, toMainWindow;
};

void DrawTabMenu(App& app, size_t index, const std::vector<size_t>& tabs, TabRequest& request) {
    if (!BeginContextMenu()) return;
    const Document& document = app.documents[index];
    if (MenuEntry("Close")) request.close = index;
    if (MenuEntry("Close Others", nullptr, nullptr, false, tabs.size() > 1)) request.close = index, request.closesOthers = true;
    if (Conversation* chat = document.IsChat() ? app.chat.Find(document.Name()) : nullptr) {
        if (MenuEntry("Rename...", icon::kPencil, nullptr, false, !chat->IsNew())) app.Activate(index), app.chat.AskName(document.Name());
        if (MenuEntry("Mark as unread", icon::kCircleDot, nullptr, false, !app.chat.IsSeen(*chat) && !chat->hasNews)) chat->hasNews = true;
    }
    ImGui::Separator();
    if (MenuEntry("Split Right", icon::kPanelRight)) request.split = {index, Side::Right};
    if (MenuEntry("Split Down", icon::kPanelBottom)) request.split = {index, Side::Down};
    if (MenuEntry("Move into New Window")) request.toNewWindow = index;
    if (!app.IsInMain(document.group) && MenuEntry("Move into Main Window")) request.toMainWindow = index;
    if (!document.path.empty() && !IsUntitled(document.path)) {
        ImGui::Separator();
        const std::filesystem::path file = app.Resolve(document.path);
        if (MenuEntry("Copy Path")) ImGui::SetClipboardText(PathText(file).c_str());
        if (MenuEntry("Copy Relative Path")) ImGui::SetClipboardText(document.path.c_str());
        if (MenuEntry("Reveal in File Explorer")) app.host.OpenFolder(file.parent_path());
    }
    ImGui::EndPopup();
}

constexpr float kTabPadding = 10, kTabClose = 20, kAroundTitle = kTabPadding + metric::kTwistie + 6 + kTabClose + 4;

/// `place` is where the tab is among the tabs of its group, which `isFocused` says is the active one.
void DrawTab(App& app, const std::vector<size_t>& tabs, size_t place, bool isFront, bool isFocused, float height, TabRequest& request, GroupFrame& frame) {
    const size_t index = tabs[place];
    const Document& document = app.documents[index];
    const bool isDirty = app.IsDirty(document);
    const std::string label = app.TitleOf(document);
    const float padding = Px(kTabPadding), image = Px(metric::kTwistie), close = Px(kTabClose);
    const ImVec2 text = ImGui::CalcTextSize(label.c_str());
    // A title longer than the row is cut, so that the button that closes the tab stays in sight.
    const float around = Px(kAroundTitle), shown = std::min(text.x, std::max(ImGui::GetWindowWidth() - around, Px(40))), width = around + shown;
    ImGui::PushID(document.Name().c_str());
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##tab", {width, height});
    NameItem(label);
    const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    frame.tabs.push_back({index, {from, to}});
    const bool isHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    if (ImGui::IsItemActivated()) app.Activate(index);
    // A click on a conversation is as a click in it; at the press, the keyboard would take the tab from the mouse that drags it.
    if (ImGui::IsItemDeactivated() && document.IsChat() && g_dragged.empty() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) app.chat.wantsFocus = true;
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        g_dragged = document.Name(), g_draggedFrom = document.group;
        // Along the row of tabs it changes place; out of it, it goes to another group when it is let go.
        if (mouse.y >= from.y && mouse.y < to.y) {
            if (mouse.x < from.x && place > 0) request.swap = {tabs[place - 1], index};
            if (mouse.x > to.x && place + 1 < tabs.size()) request.swap = {index, tabs[place + 1]};
        }
    }
    if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) request.close = index;
    const Conversation* chat = document.IsChat() ? app.chat.Find(document.Name()) : nullptr;
    if (chat) NameItem(document.Name()); // the title changes, the name stays
    const std::string behind = chat ? BackgroundText(chat->Lines().Background().Working()) : "", prompt = chat ? chat->Prompt() + (behind.empty() ? "" : "\n" + behind) : "";
    if (chat && !chat->IsNew() && isHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) app.chat.AskName(document.Name());
    Tooltip(chat ? prompt.c_str() : document.IsPanel() ? (label + ", a panel of a mod").c_str() : document.IsPreview() ? ("Preview of " + document.Previewed()).c_str() : IsUntitled(document.path) ? (label + ", without a file").c_str() : document.Name().c_str());
    DrawTabMenu(app, index, tabs, request);
    if ((isFocused && app.selectDocumentTab) || (isFront && frame.showsFront)) ImGui::SetScrollHereX(0.5f);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (isFront) draw->AddRectFilled({from.x, from.y + Px(4)}, to, color::kPanel, Px(metric::kCorner), ImDrawFlags_RoundCornersTop);
    else if (isHovered) draw->AddRectFilled({from.x + Px(2), from.y + Px(4)}, {to.x - Px(2), to.y - Px(4)}, color::kHover, Px(metric::kCorner));
    const float y = from.y + (height - text.y) * 0.5f;
    const char status = document.path.empty() ? 0 : app.git.StatusOf(app.Resolve(document.path));
    // A conversation tells by its colour that it works, or a command of it in the background, asks, has news that the person did not see, or stands still with work left.
    const bool isAsking = chat && (!chat->Questions().empty() || chat->IsBlocked() || chat->WaitsForPerson() || !OwnAgents::AskingOf(app, *chat).empty()), hasNews = chat && chat->hasNews && !isFront;
    const ImU32 tint = chat && chat->StandsStill() ? color::kRed : isAsking ? color::kGold : chat && (chat->IsWorking() || (!behind.empty() && !hasNews)) ? color::kBlue : hasNews || status == '?' || status == 'A' ? color::kGreen : status ? color::kGold : isFocused ? color::kText : color::kMuted;
    const Logo sign = chat ? LogoOf(*chat) : Logo{document.icon, document.path.empty() ? color::kMuted : IconOf(document.path).tint};
    draw->AddText({from.x + padding, y}, sign.tint, sign.sign);
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::RenderTextEllipsis(draw, {from.x + padding + image, y}, {from.x + padding + image + shown, y + text.y}, from.x + padding + image + shown, label.c_str(), nullptr, &text);
    ImGui::PopStyleColor();

    ImGui::SetCursorScreenPos({to.x - close - Px(4), from.y + (height - close) * 0.5f});
    if (ImGui::InvisibleButton("##close", {close, close})) request.close = index;
    if (chat && (isFront || isHovered)) Tooltip("Close. The conversation stays in the list");
    else NameItem("Close " + label);
    const bool isOverClose = ImGui::IsItemHovered();
    if (isOverClose) draw->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), color::kSelection, Px(metric::kSmallCorner));
    if (isFront || isHovered || isOverClose || isDirty) {
        const char* mark = isDirty && !isOverClose ? "\u25CF" : icon::kX;
        const ImVec2 size = ImGui::CalcTextSize(mark), corner = ImGui::GetItemRectMin();
        draw->AddText({corner.x + (close - size.x) * 0.5f, corner.y + (close - size.y) * 0.5f}, color::kText, mark);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos({to.x, from.y});
}

void DrawTabs(App& app, int group, float width, float height, GroupFrame& frame) {
    const std::vector<size_t> tabs = app.TabsOf(group);
    const GroupNode* node = app.NodeOf(group);
    const bool isFocused = group == app.activeGroup;
    const auto front = std::ranges::find_if(tabs, [&](size_t tab) { return node && app.documents[tab].Name() == node->active; });
    const bool isPreview = front != tabs.end() && app.documents[*front].IsPreview(), canPreview = isPreview || (front != tabs.end() && HasPreview(app.documents[*front].path));
    // The conversation in front has its buttons here, and no row of its own under the tabs.
    const std::string chat = front != tabs.end() && app.documents[*front].IsChat() ? app.documents[*front].Name() : "";
    float titles = 0;
    for (const size_t tab : tabs) titles += Px(kAroundTitle) + ImGui::CalcTextSize(app.TitleOf(app.documents[tab]).c_str()).x;
    const float own = Px(kCommandWidth) * (canPreview ? 2 : 1), actions = own + (chat.empty() ? 0 : app.chat.FitTop(chat, width - own, titles));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kStrip);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##tabs", {width - actions, height}, 0, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::GetIO().MouseWheel != 0) ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * Px(80));
    TabRequest request;
    frame.showsFront = std::exchange(*ImGui::GetStateStorage()->GetFloatRef(ImGui::GetID("##needed")), titles + actions - width) != titles + actions - width;
    for (size_t i = 0; i < tabs.size(); ++i) {
        const bool isFront = node && app.documents[tabs[i]].Name() == node->active;
        DrawTab(app, tabs, i, isFront, isFront && isFocused, height, request, frame);
    }
    ImGui::Dummy({1, 1}); // the end of the last tab counts for the scroll
    ImGui::EndChild();
    const ImVec2 corner = ImGui::GetItemRectMin();
    ImGui::GetWindowDrawList()->AddRectFilled({corner.x + width - actions, corner.y}, {corner.x + width, corner.y + height}, color::kStrip);
    ImGui::SetCursorScreenPos({corner.x + width - actions + Px(metric::kGap) / 2, corner.y + (height - Px(metric::kAction)) * 0.5f});
    if (!chat.empty()) {
        ImGui::SetCursorScreenPos({corner.x + width - actions, ImGui::GetCursorScreenPos().y});
        ImGui::PushID(chat.c_str());
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, frame.spacing);
        app.chat.DrawTop(app, chat, width);
        ImGui::PopStyleVar();
        ImGui::PopID();
        ImGui::SetCursorScreenPos({corner.x + width - own + Px(metric::kGap) / 2, corner.y + (height - Px(metric::kAction)) * 0.5f});
    }
    if (canPreview) {
        const char* command = isPreview ? "markdown.preview" : "markdown.preview-side";
        if (IconButton("preview", isPreview ? icon::kFileCode : icon::kEye, isPreview ? "Show Source" : TitleWithKeys(command).c_str())) app.FocusGroup(group), RunCommand(app, command);
        ImGui::SetCursorScreenPos({corner.x + width - Px(kCommandWidth) + Px(metric::kGap) / 2, corner.y + (height - Px(metric::kAction)) * 0.5f});
    }
    if (IconButton("split", icon::kPanelRight, TitleWithKeys("view.split-right").c_str())) app.FocusGroup(group), RunCommand(app, "view.split-right");
    ImGui::SetCursorScreenPos({corner.x, corner.y + height});
    if (request.swap) std::swap(app.documents[request.swap->first], app.documents[request.swap->second]), app.SettleGroups();
    if (request.split) app.Activate(request.split->first), app.SplitActive(request.split->second);
    if (request.toNewWindow) app.MoveTabToNewWindow(*request.toNewWindow);
    if (request.toMainWindow) app.MoveTab(*request.toMainWindow, app.mainGroup);
    if (request.close && !request.closesOthers) app.CloseDocument(*request.close);
    if (request.close && request.closesOthers) {
        const std::string kept = app.documents[*request.close].Name();
        for (size_t i = tabs.size(); i-- > 0;)
            if (app.documents[tabs[i]].Name() != kept && !app.IsDirty(app.documents[tabs[i]])) app.CloseDocument(tabs[i]);
    }
}

/// The path of the document. Without room for all of it, the first folders go away.
void DrawPath(const Document& document, float height) {
    ImGui::SetCursorPos({Px(metric::kWideMargin), ImGui::GetCursorPosY() + (height - ImGui::GetFontSize()) * 0.5f});
    std::string rest = document.Name();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(metric::kGap), 0));
    const float room = ImGui::GetContentRegionAvail().x - Px(metric::kMargin), between = ImGui::CalcTextSize(icon::kChevronRight).x + 2 * Px(metric::kGap);
    const auto width = [&] { return ImGui::CalcTextSize(rest.c_str()).x + static_cast<float>(std::ranges::count(rest, '/')) * between; };
    while (width() > room && rest.contains('/')) rest.erase(0, rest.find('/') + 1);
    for (size_t slash = rest.find('/'); slash != std::string::npos; slash = rest.find('/')) {
        Muted(rest.substr(0, slash).c_str());
        ImGui::SameLine();
        Tinted(icon::kChevronRight, color::kFaint);
        ImGui::SameLine();
        rest.erase(0, slash + 1);
    }
    ClippedText(rest.c_str(), std::max(room, 1.0f), color::kMuted);
    ImGui::PopStyleVar();
}

// ─── Groups ─────────────────────────────────────────────────────────────────

/// Every document gets its first BeginFrame before its first Draw, also the one that a click opens halfway through a frame.
void BeginDocument(App& app, const Editor*& begun) {
    Editor* editor = app.ActiveEditor();
    if (!editor || editor == begun) return;
    editor->BeginFrame(app, begun ? 0 : ImGui::GetIO().DeltaTime);
    begun = editor;
}

/// A group without tabs, beside others.
void DrawEmptyGroup(App& app, int group) {
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const char* text = "Drop a tab here, or open a file";
    const ImVec2 size = ImGui::CalcTextSize(text);
    ImGui::SetCursorPos({std::max(Px(metric::kMargin), (area.x - size.x) * 0.5f), area.y * 0.4f});
    Muted(text);
    ImGui::SetCursorPosX(std::max(Px(metric::kMargin), (area.x - Px(140)) * 0.5f));
    if (TextButton(icon::kX, "Close Group", false, Px(140))) app.CloseGroup(group);
}

/// The tabs of a group, the path of the one in front and its editor.
void DrawGroup(App& app, int group, const Editor*& begun, GroupFrame& frame) {
    const int version = app.groupsVersion;
    const float width = ImGui::GetContentRegionAvail().x;
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) frame.focus = group;
    frame.spacing = ImGui::GetStyle().ItemSpacing;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    const ImVec2 top = ImGui::GetCursorScreenPos();
    if (!app.TabsOf(group).empty()) DrawTabs(app, group, width, Px(metric::kTabs), frame);
    frame.groups.back().strip = {top, {top.x + width, top.y + Px(metric::kTabs)}};
    if (app.groupsVersion != version) return ImGui::PopStyleVar(); // a tab closed the group
    const GroupNode* node = app.NodeOf(group);
    const auto front = std::ranges::find_if(app.documents, [&](const Document& document) { return document.group == group && document.Name() == node->active; });
    if (front != app.documents.end() && !front->path.empty()) {
        const float y = ImGui::GetCursorPosY();
        DrawPath(*front, Px(metric::kPath));
        ImGui::SetCursorPos({1, y + Px(metric::kPath)});
    }
    ImGui::PopStyleVar();
    if (front == app.documents.end()) return std::ranges::all_of(app.documents, &Document::IsPanel) || (app.groups.IsGroup() && app.IsInMain(group)) ? DrawStartPage(app) : DrawEmptyGroup(app, group);
    if (group == app.activeGroup) BeginDocument(app, begun);
    app.EditorOf(static_cast<size_t>(front - app.documents.begin()));
    const std::shared_ptr<Editor> editor = front->editor; // drawing can open or close a document
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(("##document" + front->Name()).c_str());
    ImGui::PopStyleVar();
    if (group == app.activeGroup && std::exchange(app.focusMovedTab, false)) {
        ImGui::SetWindowFocus();
        if (front->IsChat()) ImGui::SetNextWindowFocus(), app.chat.wantsFocus = true; // its panel too, where a question has no field for the text
    }
    editor->Draw(app);
    ImGui::EndChild();
}

/// The line between two children of a branch, which the mouse moves to give room from one to the other.
void DrawGroupEdge(GroupNode& node, size_t index, ImVec2 place, ImVec2 size, float whole) {
    ImGui::SetCursorPos(place);
    ImGui::PushID(GroupsOf(node.children[index]).front());
    ImGui::InvisibleButton("##group-edge", {std::max(size.x, 1.0f), std::max(size.y, 1.0f)});
    ImGui::PopID();
    const bool isActive = ImGui::IsItemActive();
    if (ImGui::IsItemHovered() || isActive) {
        ImGui::SetMouseCursor(node.isRow ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
        ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), color::kSelection, Px(2));
    }
    const float moved = node.isRow ? ImGui::GetIO().MouseDelta.x : ImGui::GetIO().MouseDelta.y;
    if (!isActive || moved == 0 || whole <= 0) return;
    const float pair = node.shares[index] + node.shares[index + 1], lowest = std::min(Px(kNarrowestGroup) / whole, pair / 2);
    node.shares[index] = std::clamp(node.shares[index] + moved / whole, lowest, pair - lowest);
    node.shares[index + 1] = pair - node.shares[index];
}

/// A group in its block, or the children of a branch side by side or one under the other.
void DrawGroups(App& app, GroupNode& node, ImVec2 place, ImVec2 size, const Editor*& begun, GroupFrame& frame) {
    if (node.IsGroup()) {
        // The window of ImGui has the number of the group, so that it keeps its keyboard and its scroll when another one comes before it.
        const std::string block = std::format("##group{}", node.group), name = ++frame.count == 1 ? "center" : std::format("center{}", frame.count);
        const ImVec2 corner = ImGui::GetWindowPos();
        frame.groups.push_back({node.group, ImGui::GetCurrentWindow()->RootWindow, {{corner.x + place.x, corner.y + place.y}, {corner.x + place.x + size.x, corner.y + place.y + size.y}}, {}});
        const bool isVisible = BeginBlock(block.c_str(), place, size);
        NameBlock(name);
        if (isVisible) DrawGroup(app, node.group, begun, frame);
        ImGui::EndChild();
        return;
    }
    const int version = app.groupsVersion;
    const float total = node.isRow ? size.x : size.y, gap = Px(kGap), whole = total - gap * static_cast<float>(node.children.size() - 1);
    float at = 0;
    for (size_t i = 0; i < node.children.size(); ++i) {
        const float length = std::max(1.0f, i + 1 == node.children.size() ? total - at : whole * node.shares[i]); // the last one takes what is left
        const ImVec2 childPlace = node.isRow ? ImVec2(place.x + at, place.y) : ImVec2(place.x, place.y + at);
        const ImVec2 childSize = node.isRow ? ImVec2(length, size.y) : ImVec2(size.x, length);
        DrawGroups(app, node.children[i], childPlace, childSize, begun, frame);
        if (app.groupsVersion != version) return; // the tree changed under the drawing, and the next frame draws it again
        at += length;
        if (i + 1 == node.children.size()) break;
        DrawGroupEdge(node, i, node.isRow ? ImVec2(place.x + at, place.y) : ImVec2(place.x, place.y + at), node.isRow ? ImVec2(gap, size.y) : ImVec2(size.x, gap), whole);
        at += gap;
    }
}

/// The side of a group that a tab dropped at this point goes to, or none for the group itself.
std::optional<Side> SideOf(const ImRect& body, ImVec2 point) {
    const float x = (point.x - body.Min.x) / std::max(body.GetWidth(), 1.0f), y = (point.y - body.Min.y) / std::max(body.GetHeight(), 1.0f);
    if (x < 0.25f) return Side::Left;
    if (x > 0.75f) return Side::Right;
    if (y < 0.25f) return Side::Up;
    if (y > 0.75f) return Side::Down;
    return std::nullopt;
}

/// The part of a group that lights up under a tab that is dragged over it.
ImRect DropRect(const ImRect& body, std::optional<Side> side) {
    const ImVec2 middle = body.GetCenter();
    switch (side.value_or(Side::Left)) {
    case Side::Left: return side ? ImRect(body.Min, {middle.x, body.Max.y}) : body;
    case Side::Right: return {{middle.x, body.Min.y}, body.Max};
    case Side::Up: return {body.Min, {body.Max.x, middle.y}};
    case Side::Down: return {{body.Min.x, middle.y}, body.Max};
    }
    return body;
}

/// The mouse is over a window with groups, or over any part of the main one.
bool IsOverWindow(const App& app, ImVec2 mouse) {
    const ImGuiViewport* main = ImGui::GetMainViewport();
    return ImRect(main->Pos, {main->Pos.x + main->Size.x, main->Pos.y + main->Size.y}).Contains(mouse) ||
           std::ranges::any_of(app.windows, [&](const TabWindow& each) { return ImRect(each.left, each.top, each.left + each.width, each.top + each.height).Contains(mouse); });
}

/// When the person goes to another window of Windows, its group becomes the active one, so that keys and commands are for its tabs. When a
/// command makes a group of another window the active one, that window comes to the front, but never over another program.
void FollowFocus(App& app, const GroupFrame& frame) {
    const ImGuiID focused = ImGui::GetCurrentContext()->PlatformLastFocusedViewportId;
    const bool isChanged = std::exchange(g_activeBefore, app.activeGroup) != app.activeGroup;
    const auto place = std::ranges::find_if(frame.groups, [&](const GroupPlace& each) { return each.root->Viewport && each.root->Viewport->ID == focused; });
    if (place == frame.groups.end()) return;
    const bool isNew = std::exchange(g_focused, focused) != focused;
    if (&app.TreeOf(app.activeGroup) == &app.TreeOf(place->group)) return;
    if (isNew && !frame.focus) {
        const auto window = std::ranges::find_if(app.windows, [&](const TabWindow& each) { return FindGroup(each.groups, place->group) != nullptr; });
        app.FocusGroup(window == app.windows.end() ? app.mainGroup : window->lastGroup);
        g_activeBefore = app.activeGroup;
    } else if (isChanged && (place->root->Viewport->Flags & ImGuiViewportFlags_IsFocused)) {
        const auto active = std::ranges::find(frame.groups, app.activeGroup, &GroupPlace::group);
        if (active != frame.groups.end() && active->root->Viewport->PlatformHandleRaw) ImGui::GetPlatformIO().Platform_SetWindowFocus(active->root->Viewport);
    }
}

/// The window of Windows under the mouse while it drags, null over none of the editor and in a check without real windows.
const ImGuiViewport* ViewportUnderMouse() {
    const ImGuiIO& io = ImGui::GetIO();
    if (!(io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)) return nullptr;
    return io.BackendFlags & ImGuiBackendFlags_HasMouseHoveredViewport ? ImGui::FindViewportByID(io.MouseHoveredViewport) : ImGui::FindHoveredViewportFromPlatformWindowStack(io.MousePos);
}

/// What the groups asked for in this frame: the focus that a click gives, and the tab that the mouse dragged and let go.
void FinishGroups(App& app, const GroupFrame& frame) {
    app.selectDocumentTab = false;
    if (frame.focus && frame.focus != app.activeGroup) app.FocusGroup(frame.focus);
    FollowFocus(app, frame);
    if (g_dragged.empty()) return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const auto dragged = std::ranges::find(app.documents, g_dragged, &Document::Name);
    // Windows can lie one over the other, and the tab goes to the one that is seen. ImGui keeps the mouse in the window where the drag began.
    const ImGuiWindow* hovered = ImGui::GetCurrentContext()->HoveredWindow;
    const ImGuiViewport* under = ViewportUnderMouse();
    const auto seen = std::ranges::find_if(frame.groups, [&](const GroupPlace& each) { return under ? each.root->Viewport == under : hovered && each.root == hovered->RootWindow; });
    const ImGuiWindow* top = seen == frame.groups.end() ? nullptr : seen->root;
    const auto over = std::ranges::find_if(frame.groups, [&](const GroupPlace& each) { return each.whole.Contains(mouse) && (!top || each.root == top); });
    const bool isDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (dragged != app.documents.end() && ImGui::IsMousePosValid(&mouse) && !IsOverWindow(app, mouse)) {
        if (isDown) return ImGui::SetTooltip("Move into New Window");
        g_dragged.clear();
        return app.MoveTabToNewWindow(static_cast<size_t>(dragged - app.documents.begin()), std::pair(mouse.x, mouse.y));
    }
    if (dragged == app.documents.end() || over == frame.groups.end() || (over->group == g_draggedFrom && over->strip.Contains(mouse))) {
        if (!isDown) g_dragged.clear();
        return;
    }
    const ImRect body(over->strip.Max.x > over->strip.Min.x ? ImVec2(over->whole.Min.x, over->strip.Max.y) : over->whole.Min, over->whole.Max);
    const bool isOnStrip = over->strip.Contains(mouse);
    const std::optional<Side> side = isOnStrip ? std::nullopt : SideOf(body, mouse);
    const bool isSame = over->group == g_draggedFrom && !side;
    if (isDown) {
        if (!isSame) ImGui::GetForegroundDrawList(over->root->Viewport)->AddRectFilled(isOnStrip ? over->strip.Min : DropRect(body, side).Min, isOnStrip ? over->strip.Max : DropRect(body, side).Max, (color::kAccent & ~IM_COL32_A_MASK) | (0x40u << IM_COL32_A_SHIFT), Px(metric::kCorner));
        return;
    }
    const size_t index = static_cast<size_t>(dragged - app.documents.begin());
    g_dragged.clear();
    if (isSame) return;
    if (side) return app.MoveTabToNewGroup(index, over->group, *side);
    std::optional<size_t> before;
    for (const TabPlace& tab : frame.tabs)
        if (isOnStrip && tab.rect.Contains(mouse) && app.documents[tab.index].group == over->group) before = tab.index;
    app.MoveTab(index, over->group, before);
}

// ─── Blocks ─────────────────────────────────────────────────────────────────

void DrawSide(App& app) {
    constexpr struct { const char* title; void (*draw)(App&); } kViews[] = {{"EXPLORER", DrawExplorer}, {"SEARCH", DrawSearch}, {"SOURCE CONTROL", DrawChanges}, {"PULL REQUESTS", DrawPulls}, {"ASSETS", DrawAssets}};
    if (app.panels.view == SideView::Assets && !GetSettings().On("team.enabled")) app.panels.view = SideView::Files;
    const auto& view = kViews[static_cast<int>(app.panels.view)];
    const float height = Px(metric::kPanelTitle);
    ImGui::SetCursorPos({Px(metric::kWideMargin), (height - ImGui::GetFontSize()) * 0.5f});
    PushText(nullptr, metric::kTinyText);
    Muted(view.title);
    ImGui::PopFont();
    ImGui::SetCursorPos({1, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kMargin), 0));
    ImGui::BeginChild(view.title, {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    view.draw(app);
    ImGui::EndChild();
}

void DrawBottom(App& app) {
    constexpr void (*kPanels[])(App&) = {DrawProblems, DrawOutput, DrawTerminal};
    const float height = Px(metric::kPanelTitle);
    ImGui::SetCursorPos({Px(metric::kMargin), Px(3)});
    PushText(nullptr, metric::kSmallText);
    app.panels.tab = static_cast<BottomTab>(TabRow("panels", static_cast<int>(app.panels.tab), {"Problems", "Output", "Terminal"}));
    ImGui::PopFont();
    ImGui::SetCursorPos({ImGui::GetWindowWidth() - Px(metric::kAction + metric::kMargin), (height - Px(metric::kAction)) * 0.5f});
    if (IconButton("hide", icon::kX, "Hide Panel")) app.panels.bottom = false;
    ImGui::SetCursorPos({1, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kMargin), Px(metric::kGap)));
    ImGui::BeginChild("##panel", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    kPanels[static_cast<int>(app.panels.tab)](app);
    ImGui::EndChild();
}

/// All the blocks between the two bars.
void DrawBlocks(App& app, const Editor*& begun, GroupFrame& frame) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kTitle);
    ImGui::Begin("##workbench", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNavFocus |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);

    Panels& panels = app.panels;
    const bool hasSide = panels.side, hasBottom = panels.bottom;
    const float unit = Px(1), gap = Px(kGap), height = viewport->WorkSize.y, all = viewport->WorkSize.x / unit;
    // A window that became small takes from the side bar, and gives it back when it grows.
    const float fixed = metric::kActivityBar + 2 * kGap + (hasSide ? kGap : 0);
    const float sideRoom = all - fixed - kNarrowestCenter;
    const float sideWidth = hasSide ? std::clamp(panels.sideWidth, kNarrowestSide, std::max(kNarrowestSide, sideRoom)) : 0;
    const float bottomRoom = height / unit - kLowestDocument - kGap;
    const float bottomHeight = hasBottom ? std::clamp(panels.bottomHeight, kLowestPanel, std::max(kLowestPanel, bottomRoom)) : 0;

    float x = gap;
    ImGui::SetCursorPos({x, 0});
    ImGui::BeginChild("##activity", {Px(metric::kActivityBar), height}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    DrawActivityBar(app);
    ImGui::EndChild();
    x += Px(metric::kActivityBar);
    if (hasSide) {
        if (BeginBlock("##side", {x, 0}, {Px(sideWidth), height})) DrawSide(app);
        ImGui::EndChild();
        x += Px(sideWidth);
        DrawSplitter("##side-edge", {x, 0}, {gap, height}, panels.sideWidth = sideWidth, 1, kNarrowestSide, sideRoom);
        x += gap;
    }
    const float center = viewport->WorkSize.x - x - gap, documentHeight = height - (hasBottom ? Px(bottomHeight) + gap : 0);
    app.groupsWidth = center / unit;
    DrawGroups(app, app.groups, {x, 0}, {center, documentHeight}, begun, frame);
    if (hasBottom) {
        DrawSplitter("##bottom-edge", {x, documentHeight}, {center, gap}, panels.bottomHeight = bottomHeight, -1, kLowestPanel, bottomRoom);
        if (BeginBlock("##bottom", {x, documentHeight + gap}, {center, Px(bottomHeight)})) DrawBottom(app);
        ImGui::EndChild();
    }
    ImGui::End();
}

/// A part of the title bar to grab stays on a screen, also when the tab was let go at an edge. A place on a screen that is not there any
/// more becomes one over the main window.
void BringToScreen(TabWindow& window) {
    const float title = Px(30), grip = Px(120);
    const ImRect bar(window.left, window.top, window.left + window.width, window.top + Px(metric::kTabs));
    for (const ImGuiPlatformMonitor& screen : ImGui::GetPlatformIO().Monitors) {
        const ImRect area(screen.WorkPos, {screen.WorkPos.x + screen.WorkSize.x, screen.WorkPos.y + screen.WorkSize.y});
        if (!area.Overlaps(bar)) continue;
        window.left = std::clamp(window.left, area.Min.x - window.width + grip, area.Max.x - grip);
        window.top = std::clamp(window.top, area.Min.y + title, area.Max.y - title);
        return;
    }
    const ImGuiViewport* main = ImGui::GetMainViewport();
    window.left = main->Pos.x + (main->Size.x - window.width) / 2, window.top = main->Pos.y + (main->Size.y - window.height) / 2;
}

/// A window beside the main one: its groups, and nothing else. On the screen it is a window of Windows with the title bar of Windows; in a
/// check without real windows it lies inside of the main one.
void DrawTabWindow(App& app, int number, const Editor*& begun, GroupFrame& frame) {
    TabWindow* window = app.WindowOf(number);
    if (!window) return;
    const bool isReal = ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable;
    if (window->width <= 0) {
        const ImGuiViewport* main = ImGui::GetMainViewport();
        const bool isPlaced = isReal && (window->left != 0 || window->top != 0); // where the tab was let go
        window->width = std::min(Px(900), main->Size.x * 0.8f), window->height = std::min(Px(650), main->Size.y * 0.8f);
        window->left = isPlaced ? window->left - Px(60) : main->Pos.x + (main->Size.x - window->width) / 2;
        window->top = isPlaced ? window->top - Px(metric::kTabs) / 2 : main->Pos.y + (main->Size.y - window->height) / 2;
    }
    if (isReal && !window->handle) BringToScreen(*window);
    ImGui::SetNextWindowPos({window->left, window->top}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSize({window->width, window->height}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints({Px(320), Px(240)}, {FLT_MAX, FLT_MAX});
    ImGuiWindowClass kind;
    kind.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
    kind.ViewportFlagsOverrideClear = ImGuiViewportFlags_NoDecoration | ImGuiViewportFlags_NoTaskBarIcon;
    ImGui::SetNextWindowClass(&kind);
    const auto front = std::ranges::find(app.documents, app.NodeOf(GroupsOf(window->groups).front())->active, &Document::Name);
    const std::string title = std::format("{} - {}###tab-window{}", front == app.documents.end() ? "" : app.TitleOf(*front), app.ProjectName(), number);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kTitle);
    bool isOpen = true;
    ImGui::Begin(title.c_str(), &isOpen, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                             (isReal ? ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove : 0));
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    ImGuiViewport* viewport = ImGui::GetWindowViewport();
    if (isReal && viewport->PlatformHandleRaw && std::exchange(window->handle, viewport->PlatformHandleRaw) != viewport->PlatformHandleRaw && window->isMaximized) app.host.Maximize(window->handle);
    else if (!isReal || (window->handle && !(viewport->Flags & ImGuiViewportFlags_IsMinimized))) {
        window->isMaximized = isReal && app.host.IsMaximized(window->handle);
        if (!window->isMaximized) window->left = ImGui::GetWindowPos().x, window->top = ImGui::GetWindowPos().y, window->width = ImGui::GetWindowSize().x, window->height = ImGui::GetWindowSize().y;
    }
    if (FindGroup(window->groups, app.activeGroup)) g_front = viewport;
    const float gap = Px(kGap);
    const ImVec2 from = ImGui::GetCursorPos(), room = ImGui::GetContentRegionAvail();
    DrawGroups(app, window->groups, {from.x + gap, from.y}, {room.x - 2 * gap, room.y - gap}, begun, frame);
    ImGui::End();
    if (!isOpen) app.CloseWindow(number);
}

/// All of them in each frame, because Windows closes the window of one that is left out.
void DrawTabWindows(App& app, const Editor*& begun, GroupFrame& frame) {
    std::vector<int> numbers;
    for (const TabWindow& each : app.windows) numbers.push_back(each.number);
    for (const int number : numbers) DrawTabWindow(app, number, begun, frame);
}

// ─── Over everything ────────────────────────────────────────────────────────

void DrawToasts(App& app) {
    ImGuiViewport* viewport = FrontViewport();
    ImDrawList* draw = ImGui::GetForegroundDrawList(viewport);
    float bottom = viewport->Pos.y + viewport->Size.y - Px(44) - DrawPortNotice(app);
    const float widest = std::min(Px(560), viewport->Size.x * 0.6f);
    for (auto toast = app.toasts.rbegin(); toast != app.toasts.rend(); ++toast) {
        const bool isError = toast->level == LogLevel::Error, isWarning = toast->level == LogLevel::Warning;
        const ImU32 tint = isError ? color::kRed : isWarning ? color::kGold : color::kBlue;
        const std::string text = Labeled(isError ? icon::kCircleAlert : isWarning ? icon::kTriangleAlert : icon::kInfo, toast->text);
        const ImVec2 size = ImGui::CalcTextSize(text.c_str(), nullptr, false, widest);
        const ImVec2 to(viewport->Pos.x + viewport->Size.x - Px(16), bottom), from(to.x - size.x - Px(28), to.y - size.y - Px(20));
        draw->AddRectFilled(from, to, color::kSurface, Px(metric::kCorner));
        draw->AddRect(from, to, color::kLine, Px(metric::kCorner));
        draw->AddRectFilled(from, {from.x + Px(3), to.y}, tint, Px(metric::kCorner), ImDrawFlags_RoundCornersLeft);
        draw->AddText(nullptr, 0, {from.x + Px(14), from.y + Px(10)}, color::kText, text.c_str(), nullptr, widest);
        bottom = from.y - Px(8);
    }
}

/// Leaves in the log what the person did, so that a crash report tells how to get there. Never what was typed.
void LogActions() {
    if (!GetSettings().On("reports.mouse")) return;
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    const ImGuiWindow* window = ImGui::GetCurrentContext()->HoveredWindow;
    for (int button = 0; button < ImGuiMouseButton_COUNT; ++button)
        if (ImGui::IsMouseClicked(button)) WriteLog("info", "Mouse", std::format("button {} at {:.0f} {:.0f} in {}", button, io.MousePos.x - origin.x, io.MousePos.y - origin.y, window ? window->Name : "nothing"));
}

} // namespace

ImGuiViewport* FrontViewport() { return g_front; }
bool IsInFront(const App& app, BottomTab tab) { return app.panels.bottom && app.panels.tab == tab; }

void DrawWorkbench(App& app) {
    LogActions();
    app.mods.BeginDraw(app);
    const Editor* begun = nullptr;
    BeginDocument(app, begun);
    HandleShortcuts(app);
    DrawTitleBar(app);
    DrawStatusBar(app);
    g_front = ImGui::GetMainViewport();
    GroupFrame frame;
    DrawBlocks(app, begun, frame);
    DrawTabWindows(app, begun, frame);
    FinishGroups(app, frame);
    app.plugins.DrawPanels(app);
    app.mods.Draw(app);
    DrawPalette(app);
    app.servers.rename.Draw(app);
    DrawToasts(app);
    GetFileWork().Draw(app);
    GetReplaceWork().Draw(app);
    DrawUnsaved(app);
    app.rulebook.DrawQuestion(app);
    app.chat.DrawTrust(app);
    app.ssh.DrawQuestion(app);
    app.serviceQuestion.Draw(app);
    app.storagePage.DrawQuestion(app);
    app.containers.DrawQuestion(app);
    app.serviceKey.Draw(app);
    app.team.Draw(app);
    app.assets.Update(app);
    DrawCrashNotice(app);
    DrawGuardNotice(app);
    app.registerOffer.DrawQuestion(app);
    app.phone.Draw(app);
    app.bots.Draw(app);
    app.mods.EndFrame(app);
}

} // namespace next
