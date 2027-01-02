#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "code/script_run.h"
#include "machines/container.h"
#include "platform/files.h"
#include "settings/settings.h"
#include "terminal/container_ports.h"
#include "terminal/shell_kinds.h"
#include "terminal/shells.h"
#include "terminal/sign_fonts.h"
#include "terminal/terminal.h"
#include "terminal/terminal_links.h"
#include "terminal/terminal_screen.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <optional>

namespace next {
namespace {

constexpr float kListWidth = 160;
/// Between two shells side by side, where the mouse changes their width.
constexpr float kEdge = 7;
constexpr float kNarrowestShell = 80;
constexpr float kFindWidth = 340, kFindHeight = 34;
/// Height of a row compared with the letter, as in the terminal of VS Code.
constexpr float kRowOfLetter = 1.2f;
constexpr double kSizeSettles = 0.12;
/// Cells that a sign can fill when nothing follows it.
constexpr float kRoomAlone = 1.4f;
constexpr int kSmallestColumns = 20;
constexpr int kSmallestRows = 2;
constexpr ImU32 kSelected = IM_COL32(38, 79, 120, 255);

// ─── Drawing ────────────────────────────────────────────────────────────────

/// Letters that Consolas has, all with the same width.
bool IsRegular(char32_t letter) { return letter < 0x250 || (letter >= 0x2500 && letter < 0x2580); }

/// Draws the blocks of graphs and progress bars, which fill eighths of a cell from below or from the left. As letters they would
/// have gaps between them.
bool DrawBlock(char32_t letter, ImVec2 from, ImVec2 cell, ImU32 tint) {
    if (letter < 0x2581 || letter > 0x258F) return false;
    const ImVec2 filled = letter <= 0x2588 ? ImVec2(1, static_cast<float>(letter - 0x2580) / 8) : ImVec2(static_cast<float>(0x2590 - letter) / 8, 1);
    ImGui::GetWindowDrawList()->AddRectFilled({from.x, from.y + ImFloor(cell.y * (1 - filled.y) + 0.5f)}, {from.x + cell.x * filled.x, from.y + cell.y}, tint);
    return true;
}

void DrawRow(const TerminalRow& row, ImVec2 from, ImVec2 cell) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const std::vector<TerminalCell>& cells = row.cells;
    for (size_t start = 0; start < cells.size();) {
        const TerminalCell& first = cells[start];
        size_t end = start + 1;
        while (end < cells.size() && cells[end].color == first.color && cells[end].back == first.back && cells[end].isUnderlined == first.isUnderlined) ++end;
        const float x0 = from.x + static_cast<float>(start) * cell.x, x1 = from.x + static_cast<float>(end) * cell.x;
        const ImU32 tint = first.color ? first.color : color::kText;
        if (first.back) draw->AddRectFilled({x0, from.y}, {x1, from.y + cell.y}, first.back);
        if (first.isUnderlined) draw->AddRectFilled({x0, from.y + cell.y - 2}, {x1, from.y + cell.y - 1}, tint);
        const float y = from.y + ImFloor((cell.y - ImGui::GetFontSize()) * 0.5f);
        std::string text;
        size_t textStart = start;
        const auto flush = [&] {
            if (text.find_first_not_of(' ') != std::string::npos) draw->AddText({from.x + static_cast<float>(textStart) * cell.x, y}, tint, text.c_str());
            text.clear();
        };
        for (size_t i = start; i < end; ++i) {
            if (cells[i].isContinued) continue;
            char letter[5] = {};
            ImTextCharToUtf8(letter, cells[i].letter);
            if (!IsRegular(cells[i].letter)) {
                flush();
                // A sign of one cell may use a part of the next one when nothing is there.
                const bool isWide = i + 1 < cells.size() && cells[i + 1].isContinued, isAlone = i + 1 >= cells.size() || (cells[i + 1].letter == U' ' && !cells[i + 1].isContinued);
                const float x = from.x + static_cast<float>(i) * cell.x;
                if (!DrawBlock(cells[i].letter, {x, from.y}, cell, tint)) DrawSign(cells[i].letter, {x, y}, cell.x * (isWide ? 2 : isAlone ? kRoomAlone : 1), ImGui::GetFontSize(), tint);
                textStart = i + 1;
                continue;
            }
            if (text.empty()) textStart = i;
            text += letter;
        }
        flush();
        start = end;
    }
}

void DrawSelected(const Shell& shell, size_t index, ImVec2 from, ImVec2 cell) {
    if (!shell.from) return;
    const auto [first, last] = std::minmax(*shell.from, shell.to);
    const size_t row = shell.screen.Forgotten() + index;
    if (row < first.row || row > last.row) return;
    const int start = row == first.row ? first.column : 0, end = row == last.row ? last.column : shell.screen.Columns();
    ImGui::GetWindowDrawList()->AddRectFilled({from.x + static_cast<float>(start) * cell.x, from.y}, {from.x + static_cast<float>(end) * cell.x, from.y + cell.y}, kSelected);
}

void DrawCursor(const Shell& shell, ImVec2 origin, ImVec2 cell, bool hasKeys) {
    if (!shell.screen.ShowsCursor() || !shell.problem.empty()) return;
    const std::vector<TerminalCell>& cells = shell.screen.Row(shell.screen.CursorRow()).cells;
    const auto column = static_cast<size_t>(shell.screen.CursorColumn());
    const size_t count = column + 1 < cells.size() && cells[column + 1].isContinued ? 2 : 1;
    const ImVec2 from(origin.x + static_cast<float>(column) * cell.x, origin.y + static_cast<float>(shell.screen.CursorRow()) * cell.y), to(from.x + static_cast<float>(count) * cell.x, from.y + cell.y);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (!hasKeys) return draw->AddRect(from, to, color::kMuted);
    draw->AddRectFilled(from, to, color::kText);
    TerminalRow under{{cells.begin() + static_cast<std::ptrdiff_t>(column), cells.begin() + static_cast<std::ptrdiff_t>(column + count)}, false};
    for (TerminalCell& each : under.cells) each.color = color::kBackground, each.back = 0;
    DrawRow(under, from, cell);
}

/// Tells the shell its size, once the person lets go of the edge of the panel.
void FollowSize(Shell& shell, int columns, int rows) {
    Terminals& all = All();
    const double now = ImGui::GetTime();
    if (columns != shell.placeColumns || rows != shell.placeRows) shell.placeColumns = columns, shell.placeRows = rows, shell.sizeChanged = now;
    if (all.shown == shell.id) all.columns = columns, all.rows = rows;
    if (shell.comesBack) return; // it has the size of before until all of that was read
    if ((shell.columns == columns && shell.rows == rows && !shell.wantsSize) || (shell.isFitted && now - shell.sizeChanged < kSizeSettles)) return void(shell.isFitted = true);
    if (shell.screen.IsResizing()) return; // one at a time
    shell.columns = columns, shell.rows = rows, shell.sizeAsked = now, shell.wantsSize = false;
    shell.screen.ResizeAtRedraw(columns, rows);
    if (!std::exchange(shell.isFitted, true) || !shell.problem.empty()) Take(shell, ""), shell.screen.FinishResize(); // there is nothing to draw again
    shell.console.Resize(columns, rows);
}

/// Over the last lines, because the terminal of Windows draws the screen and leaves no row for it.
void DrawNotice(Shell& shell, float width) {
    const std::string& notice = shell.notice;
    const float margin = Px(metric::kGap), room = width - 2 * margin, button = shell.refusing.empty() ? 0 : ImGui::GetFrameHeight() + margin;
    const float height = ImGui::CalcTextSize(notice.c_str(), nullptr, false, room).y + button + 2 * margin;
    const ImVec2 from(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() - height);
    ImGui::GetWindowDrawList()->AddRectFilled(from, {from.x + width, from.y + height}, color::kSurface);
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {from.x + margin, from.y + margin}, color::kGold, notice.c_str(), nullptr, room);
    if (shell.refusing.empty()) return;
    ImGui::SetCursorScreenPos({from.x + margin, from.y + height - button});
    if (!TextButton("", "End what still runs")) return;
    const bool isEnded = KeptProcess::EndRefused(shell.refusing);
    shell.notice = isEnded ? "What ran here before was ended" : "What ran here before could not be ended. Windows did not allow it";
    if (isEnded) shell.refusing.clear();
}

void DrawShellText(App& app, Shell& shell, float width) {
    if (All().shown == shell.id && (std::exchange(All().wantsFocus, false) || ImGui::IsWindowFocused())) ImGui::SetNextWindowFocus();
    ImGui::PushID(shell.id);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
    ImGui::BeginChild("##shell", {width, 0}, 0, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::IsWindowHovered() && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right))) All().shown = shell.id;
    const float size = GetSettings().Number("terminal.text-size");
    PushText(GetFonts().mono, size / ImGui::GetStyle().FontScaleMain); // its own size, whatever the size of the rest
    const ImVec2 cell(ImGui::CalcTextSize("MMMMMMMMMM").x / 10, ImFloor(Px(size * kRowOfLetter)));
    const ImVec2 area(width - ImGui::GetStyle().ScrollbarSize, ImGui::GetWindowHeight()); // the bar has its place before there is one
    FollowSize(shell, std::max(kSmallestColumns, static_cast<int>(area.x / cell.x)), std::max(kSmallestRows, static_cast<int>(area.y / cell.y)));

    const bool hasKeys = ImGui::IsWindowFocused() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float height = static_cast<float>(shell.screen.Count()) * cell.y;
    TakeMouse(app, shell, origin, cell);
    if (hasKeys && shell.problem.empty()) TakeKeys(shell);
    const auto firstRow = static_cast<size_t>(std::max(0.0f, ImGui::GetScrollY() / cell.y));
    if (!shell.hasMoved) shell.top = shell.screen.Forgotten() + firstRow;
    const size_t lastRow = std::min(shell.screen.Count(), firstRow + static_cast<size_t>(area.y / cell.y) + 2);
    for (size_t i = firstRow; i < lastRow; ++i) {
        const ImVec2 from(origin.x, origin.y + static_cast<float>(i) * cell.y);
        DrawSelected(shell, i, from, cell);
        DrawRow(shell.screen.Row(i), from, cell);
    }
    DrawCursor(shell, origin, cell, hasKeys);
    ImGui::Dummy({area.x, std::max(height, area.y)});
    ImGui::PopFont();
    if (!shell.problem.empty()) Tinted(shell.problem.c_str(), color::kRed);
    if (!shell.notice.empty()) DrawNotice(shell, area.x);
    if (const std::optional<size_t> row = std::exchange(shell.rowToShow, {}); row && *row >= shell.screen.Forgotten()) {
        shell.followsEnd = false;
        ImGui::SetScrollY(static_cast<float>(*row - shell.screen.Forgotten()) * cell.y - area.y * 0.5f);
    } else if (shell.followsEnd) ImGui::SetScrollY(ImGui::GetScrollMaxY() + cell.y);
    else if (shell.hasMoved) ImGui::SetScrollY(static_cast<float>(shell.top - shell.screen.Forgotten()) * cell.y);
    else if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1 && ImGui::GetIO().MouseWheel == 0 && ImGui::GetCurrentWindow()->ScrollTarget.y == FLT_MAX) shell.followsEnd = true;
    shell.hasMoved = false;
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopStyleColor();
}

/// The edge on the left of a shell. The mouse gives a part of the width of one side to the other.
void DrawEdge(Shell& left, Shell& right, ImVec2 place, float height, float shareOfPixel) {
    ImGui::SetCursorPos(place);
    ImGui::PushID(right.id);
    ImGui::InvisibleButton("##edge", {Px(kEdge), std::max(1.0f, height)});
    ImGui::PopID();
    NameItem("Edge between terminals");
    const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    const float middle = ImFloor((from.x + to.x) * 0.5f);
    const bool isUsed = ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (isUsed) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    ImGui::GetWindowDrawList()->AddRectFilled({isUsed ? from.x : middle, from.y}, {isUsed ? to.x : middle + 1, to.y}, isUsed ? color::kSelection : color::kLine);
    if (!ImGui::IsItemActive() || ImGui::GetIO().MouseDelta.x == 0) return;
    const float both = left.share + right.share, least = std::min(Px(kNarrowestShell) * shareOfPixel, both * 0.5f);
    left.share = std::clamp(left.share + ImGui::GetIO().MouseDelta.x * shareOfPixel, least, both - least);
    right.share = both - left.share;
}

/// The shell in front with those beside it. Returns where the one in front ends on the right.
float DrawGroup(App& app, const Shell& shown, float width) {
    std::vector<Shell*> group;
    float shares = 0;
    for (Shell& each : All().shells)
        if (each.group == shown.group) group.push_back(&each), shares += each.share;
    ImVec2 at = ImGui::GetCursorPos();
    const float height = ImGui::GetContentRegionAvail().y, end = at.x + width, room = std::max(1.0f, width - Px(kEdge) * static_cast<float>(group.size() - 1));
    float right = end;
    for (size_t i = 0; i < group.size(); ++i) {
        if (i) DrawEdge(*group[i - 1], *group[i], {at.x - Px(kEdge), at.y}, height, shares / room);
        const float own = i + 1 == group.size() ? std::max(1.0f, end - at.x) : std::max(1.0f, ImFloor(room * group[i]->share / shares));
        ImGui::SetCursorPos(at);
        if (group[i] == &shown) right = at.x + own;
        DrawShellText(app, *group[i], own);
        at.x += own + Px(kEdge);
    }
    return right;
}

/// Selects the place of the text before the selected one, or after it with `step` 1, and the last one when there is none.
void Find(Shell& shell, int step) {
    Terminals& all = All();
    const std::vector<TerminalRange> found = FindText(shell.screen, all.wanted);
    all.foundCount = found.size(), all.foundAt = 0;
    if (found.empty()) return shell.from.reset();
    const size_t count = found.size();
    size_t at = count - 1;
    if (shell.from) {
        const Place selected = std::min(*shell.from, shell.to);
        const size_t before = static_cast<size_t>(std::ranges::lower_bound(found, selected, {}, &TerminalRange::from) - found.begin());
        const bool isOnOne = before < count && found[before].from == selected;
        at = step == 0 && isOnOne ? before : step > 0 ? (before + (isOnOne ? 1 : 0)) % count : (before + count - 1) % count;
    }
    all.foundAt = at + 1;
    shell.from = found[at].from, shell.to = found[at].to;
    shell.rowToShow = found[at].from.row;
}

/// The search over the lines, in the corner of the shell. Enter goes up, to what is older, as in VS Code.
void DrawFind(Shell& shell, ImVec2 corner) {
    Terminals& all = All();
    ImGui::SetCursorPos({corner.x - Px(kFindWidth), corner.y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
    ImGui::BeginChild("##find", {Px(kFindWidth), Px(kFindHeight)}, ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (std::exchange(all.wantsFindFocus, false)) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(Px(kFindWidth * 0.45f));
    if (ImGui::InputTextWithHint("##wanted", "Find", &all.wanted, ImGuiInputTextFlags_AutoSelectAll)) Find(shell, 0);
    NameItem("Find in Terminal");
    const bool isTyping = ImGui::IsItemActive() || ImGui::IsItemDeactivated();
    if (isTyping && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) Find(shell, ImGui::GetIO().KeyShift ? 1 : -1), all.wantsFindFocus = true;
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    Muted(all.wanted.empty() ? "" : all.foundCount == 0 ? "No results" : std::format("{} of {}", all.foundAt, all.foundCount).c_str());
    ImGui::SameLine(Px(kFindWidth) - 3 * (Px(metric::kAction) + ImGui::GetStyle().ItemSpacing.x) - ImGui::GetStyle().WindowPadding.x);
    if (IconButton("up", icon::kArrowUp, "Previous Match  (Enter)")) Find(shell, -1);
    ImGui::SameLine();
    if (IconButton("down", icon::kArrowDown, "Next Match  (Shift+Enter)")) Find(shell, 1);
    ImGui::SameLine();
    if (IconButton("close", icon::kX, "Close  (Esc)") || (isTyping && ImGui::IsKeyPressed(ImGuiKey_Escape))) all.isFinding = false, all.wantsFocus = true;
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

/// New and close, and the list when there is more than one to choose.
void DrawList(App& app, bool hasList) {
    Terminals& all = All();
    ImGui::BeginChild("##shells", {0, 0});
    if (IconButton("new", icon::kPlus, "New Terminal")) Open(app, UsualShell());
    if (hasList) ImGui::SameLine();
    if (IconButton("kinds", icon::kChevronDown, "New Terminal With...")) ImGui::OpenPopup("##kinds");
    if (BeginMenuPopup("##kinds")) {
        DrawShellEntries(app);
        ImGui::EndPopup();
    }
    if (hasList) ImGui::SameLine();
    if (IconButton("split", icon::kSquareSplitHorizontal, "Split Terminal  (Ctrl+Shift+5)", false, HasTerminal())) SplitTerminal(app);
    if (hasList) ImGui::SameLine();
    if (IconButton("end", icon::kTrash2, "Kill Terminal", false, HasTerminal())) KillTerminal(app);
    if (hasList && HasScriptOutput() && ImGui::Selectable(Labeled(icon::kPlay, ScriptName()).c_str(), all.shown == 0)) all.shown = 0;
    int ended = 0;
    for (Shell& shell : all.shells) {
        if (!hasList) break;
        ImGui::PushID(shell.id);
        const bool isBeside = std::ranges::count(all.shells, shell.group, &Shell::group) > 1;
        const ImVec2 line(ImGui::GetCursorScreenPos().x + Px(kEdge) * 0.5f, ImGui::GetCursorScreenPos().y);
        if (isBeside) ImGui::Indent(Px(kEdge));
        if (ImGui::Selectable(Labeled(icon::kSquareTerminal, shell.name).c_str(), all.shown == shell.id)) all.shown = shell.id, all.wantsFocus = true;
        // One line along those that are side by side.
        if (isBeside) ImGui::Unindent(Px(kEdge)), ImGui::GetWindowDrawList()->AddRectFilled({line.x, line.y}, {line.x + 1, ImGui::GetItemRectMax().y}, color::kFaint);
        if (BeginContextMenu("##shell")) {
            Muted("Name");
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            if (ImGui::InputText("##name", &shell.name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) ImGui::CloseCurrentPopup();
            NameItem("Name of the terminal");
            ImGui::Separator();
            if (MenuEntry("Kill Terminal", icon::kTrash2)) ended = shell.id;
            app.containers.DrawDeedEntries(app, shell.kind.devcontainer);
            ImGui::EndPopup();
        } else if (shell.name.empty()) shell.name = shell.kind.name;
        ImGui::PopID();
    }
    if (ended) CloseShell(ended);
    ImGui::EndChild();
}

} // namespace

bool TerminalHasKeys() { return ImGui::GetFrameCount() - All().keysFrame <= 1; }

bool PassesTerminal(std::string_view command, int keys) {
    if (command.starts_with("panel.") || command.starts_with("view.")) return true;
    if (command.starts_with("markdown.")) return false; // Ctrl+Shift+V pastes in a shell
    const int key = keys & ~ImGuiMod_Mask_;
    if ((key >= ImGuiKey_F5 && key <= ImGuiKey_F12 && key != ImGuiKey_F7 && key != ImGuiKey_F8) || ((keys & ImGuiMod_Ctrl) && (keys & (ImGuiMod_Shift | ImGuiMod_Alt)))) return true;
    return keys == (ImGuiMod_Ctrl | ImGuiKey_P) || keys == (ImGuiMod_Ctrl | ImGuiKey_J) || keys == (ImGuiMod_Ctrl | ImGuiKey_B);
}

void ShowScriptOutput() { All().shown = 0; }

bool HasTerminal() { return Shown() != nullptr; }

void NewTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    Open(app, UsualShell());
}

void SplitTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    const Shell* shell = Shown();
    if (shell && !shell->kind.devcontainer.empty() && !app.containers.MayStart(app)) return;
    if (shell) Open(app, ShellKind(shell->kind), shell);
    else Open(app, UsualShell());
}

void DrawShellEntries(App& app) {
    if (ImGui::IsWindowAppearing()) All().kinds = FindShells();
    for (const ShellKind& kind : All().kinds)
        if (MenuEntry(kind.name.c_str(), icon::kSquareTerminal)) app.ShowBottom(BottomTab::Terminal), Open(app, kind);
    app.containers.DrawEntries(app);
}

void WorkOnContainer(App& app, ContainerDeed deed, const fs::path& file, const std::string& name) {
    app.ShowBottom(BottomTab::Terminal);
    Terminals& all = All();
    Shell& shell = all.shells.emplace_back(all.columns, all.rows, static_cast<size_t>(GetSettings().Number("terminal.kept-lines")));
    shell.id = shell.group = all.shown = ++all.last;
    shell.kind = {std::format("Container ({})", name), {}, {}, FolderFrom::Nobody, file};
    shell.name = shell.kind.name;
    all.wantsFocus = true;
    StartWork(app, shell, deed);
}

fs::path ContainerInFront() {
    const Shell* shell = Shown();
    return shell ? shell->kind.devcontainer : fs::path();
}

std::pair<std::string, ContainerWork*> AskingContainer() {
    for (Shell& shell : All().shells)
        if (shell.box.work && shell.box.work->Question()) return {std::format("{} {}", shell.id, shell.name), &*shell.box.work};
    return {"", nullptr};
}

void KillTerminal(App& app) {
    CloseShell(All().shown);
    HideWhenEmpty(app);
}

void ClearTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    All().wantsFocus = true;
    Shell& shell = *Shown();
    shell.screen.ForgetPast();
    shell.notice.clear();
    shell.from.reset();
    shell.followsEnd = true;
    shell.console.Write(shell.kind.name == "Command Prompt" ? "\x1b" "cls\r" : "\x0c"); // the others know Ctrl+L
}

void FindInTerminal(App& app) {
    app.ShowBottom(BottomTab::Terminal);
    OpenFind();
}

std::string ShellState() {
    Shell* shell = Shown();
    if (shell) FollowFolder(*shell);
    std::string text;
    for (size_t i = 0; shell && i < shell->screen.Count(); ++i) text += shell->screen.TextOf(i) + "\n";
    text.erase(text.find_last_not_of('\n') + 1);
    std::string names;
    for (const Shell& each : All().shells) names += (names.empty() ? "" : ",") + Quoted(each.name);
    std::string widths; // of those side by side
    for (const Shell& each : All().shells)
        if (shell && each.group == shell->group) widths += (widths.empty() ? "" : ",") + std::to_string(each.screen.Columns());
    return std::format("\"shellWidths\":[{}],\"shells\":{},\"shellNames\":[{}],\"shellHasKeys\":{},\"shellAtEnd\":{},\"shellColumns\":{},\"shellMissingSigns\":{},\"shellProgram\":{},\"shellFolder\":{},\"shellNotice\":{},\"shellProblem\":{},\"shellFound\":[{},{}],\"shellSelected\":{},\"shell\":{}", widths, All().shells.size(), names, TerminalHasKeys(), shell && shell->followsEnd, shell ? shell->screen.Columns() : 0, MissingSigns(),
                       Quoted(shell ? PathText(shell->kind.program) : ""), Quoted(shell ? PathText(shell->folder) : ""), Quoted(shell ? shell->notice : ""), Quoted(shell ? shell->problem : ""), All().foundAt, All().foundCount, Quoted(shell ? SelectedText(*shell) : ""), Quoted(text));
}

void ReadTerminals(App& app) {
    ReadShells(app);
    ReadPorts(app);
    ReadScriptOutput(app);
}

void DrawTerminal(App& app) {
    ReadTerminals(app);
    Terminals& all = All();
    constexpr int kFirstFrame = 1;
    const int frame = ImGui::GetFrameCount();
    const bool isOpened = std::exchange(all.drawnFrame, frame) + 1 < frame;
    if (all.shells.empty() && !HasScriptOutput()) Open(app, UsualShell());
    // A panel that was open when the editor closed leaves the keys to the document. A script can open one from the second frame on.
    if (isOpened) all.wantsFocus = frame > kFirstFrame;
    if (!Shown() && !HasScriptOutput() && !all.shells.empty()) all.shown = all.shells.front().id;
    // What can be done with a container is in the menu of its line, so that one is there also when it is alone.
    const bool hasList = all.shells.size() + (HasScriptOutput() ? 1 : 0) > 1 || std::ranges::any_of(all.shells, [](const Shell& each) { return !each.kind.devcontainer.empty(); });
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x - Px(hasList ? kListWidth : metric::kAction) - ImGui::GetStyle().ItemSpacing.x);
    ImVec2 corner = ImGui::GetCursorPos();
    if (const Shell* shell = Shown()) corner.x = DrawGroup(app, *shell, width) - ImGui::GetStyle().ScrollbarSize;
    else all.wantsFocus = false, DrawScriptOutput(app, width);
    ImGui::SameLine();
    DrawList(app, hasList);
    if (Shell* shell = Shown(); shell && all.isFinding) DrawFind(*shell, corner);
    AskPaste();
}

} // namespace next
