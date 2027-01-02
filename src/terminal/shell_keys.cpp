#include "agent/tool_look.h"
#include "app/app.h"
#include "app/commands.h"
#include "terminal/shells.h"
#include "terminal/terminal.h"
#include "terminal/terminal_links.h"
#include "terminal/terminal_screen.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <optional>

namespace next {
namespace {

constexpr int kWheelRows = 3;
constexpr float kPasteWidth = 560;
/// What the question before a paste shows of it.
constexpr int kPasteLines = 5;

// ─── Keys ───────────────────────────────────────────────────────────────────

/// What a terminal sends for a key that is not a letter. @ref Dickey, Moy "XTerm Control Sequences", "PC-Style Function Keys"
std::string SequenceOf(ImGuiKey key, bool hasApplicationKeys) {
    const ImGuiIO& io = ImGui::GetIO();
    const int modifiers = 1 + (io.KeyShift ? 1 : 0) + (io.KeyAlt ? 2 : 0) + (io.KeyCtrl ? 4 : 0);
    const auto letter = [&](char end) { return modifiers > 1 ? std::format("\x1b[1;{}{}", modifiers, end) : std::format("\x1b{}{}", hasApplicationKeys ? 'O' : '[', end); };
    const auto number = [&](int code) { return modifiers > 1 ? std::format("\x1b[{};{}~", code, modifiers) : std::format("\x1b[{}~", code); };
    const auto function = [&](char end) { return modifiers > 1 ? std::format("\x1b[1;{}{}", modifiers, end) : std::format("\x1bO{}", end); };
    switch (key) {
    case ImGuiKey_UpArrow: return letter('A');
    case ImGuiKey_DownArrow: return letter('B');
    case ImGuiKey_RightArrow: return letter('C');
    case ImGuiKey_LeftArrow: return letter('D');
    case ImGuiKey_Home: return letter('H');
    case ImGuiKey_End: return letter('F');
    case ImGuiKey_Insert: return number(2);
    case ImGuiKey_Delete: return number(3);
    case ImGuiKey_PageUp: return number(5);
    case ImGuiKey_PageDown: return number(6);
    case ImGuiKey_F1: return function('P');
    case ImGuiKey_F2: return function('Q');
    case ImGuiKey_F3: return function('R');
    case ImGuiKey_F4: return function('S');
    case ImGuiKey_F5: return number(15);
    case ImGuiKey_F6: return number(17);
    case ImGuiKey_F7: return number(18);
    case ImGuiKey_F8: return number(19);
    case ImGuiKey_F9: return number(20);
    case ImGuiKey_F10: return number(21);
    case ImGuiKey_F11: return number(23);
    case ImGuiKey_F12: return number(24);
    case ImGuiKey_Space: return io.KeyCtrl && !io.KeyAlt ? std::string(1, '\0') : ""; // without Ctrl it comes as a letter
    case ImGuiKey_Enter: case ImGuiKey_KeypadEnter: return io.KeyAlt ? "\x1b\r" : "\r";
    case ImGuiKey_Escape: return "\x1b";
    case ImGuiKey_Tab: return io.KeyShift ? "\x1b[Z" : "\t";
    case ImGuiKey_Backspace: return io.KeyCtrl ? "\x17" : io.KeyAlt ? "\x1b\x7f" : "\x7f"; // with Ctrl a whole word goes
    default: return "";
    }
}

bool Copy(Shell& shell) {
    const std::string text = SelectedText(shell);
    if (text.empty()) return false;
    ImGui::SetClipboardText(text.c_str());
    shell.from.reset();
    return true;
}

void Paste(Shell& shell) {
    const char* clipboard = ImGui::GetClipboardText();
    if (!clipboard) return;
    std::string text;
    for (const char* letter = clipboard; *letter; ++letter) {
        if (*letter == '\n' && (letter == clipboard || letter[-1] != '\r')) text += '\r';
        else if (*letter != '\n' && *letter != '\x1b') text += *letter; // an escape could end the marks of the paste
    }
    if (shell.screen.MarksPaste()) return void(shell.console.Write("\x1b[200~" + text + "\x1b[201~"));
    if (text.find('\r') == std::string::npos) return void(shell.console.Write(text));
    All().paste = std::move(text), All().pastesTo = shell.id;
}

/// Shift+PageUp and Shift+PageDown go through the lines of before. A program of the whole screen has none.
bool ScrollsWithKeys(Shell& shell) {
    if (!ImGui::GetIO().KeyShift || shell.screen.IsFullScreen()) return false;
    const int pages = (ImGui::IsKeyPressed(ImGuiKey_PageDown) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_PageUp) ? 1 : 0);
    if (!pages) return false;
    ImGui::SetScrollY(ImGui::GetScrollY() + static_cast<float>(pages) * ImGui::GetWindowHeight());
    shell.followsEnd = false;
    return true;
}

/// Alt with an arrow goes to the shell beside this one, as in VS Code.
bool MovesBeside(const Shell& shell) {
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.KeyAlt || io.KeyCtrl || io.KeyShift) return false;
    const int step = (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? 1 : 0);
    std::vector<int> group;
    for (const Shell& each : All().shells)
        if (each.group == shell.group) group.push_back(each.id);
    if (!step || group.size() < 2) return false;
    const auto at = static_cast<size_t>(std::ranges::find(group, shell.id) - group.begin());
    All().shown = group[(at + group.size() + static_cast<size_t>(step)) % group.size()];
    All().wantsFocus = true;
    return true;
}

// ─── Mouse ──────────────────────────────────────────────────────────────────

/// Letters of a word, for a double click: a path stays whole.
bool IsOfWord(const TerminalCell& cell) { return cell.isContinued || (cell.letter > 32 && !std::u32string_view(U"()[]{}'\",;`|").contains(cell.letter)); }

void SelectWord(Shell& shell, Place at) {
    const std::vector<TerminalCell>& cells = shell.screen.Row(at.row - shell.screen.Forgotten()).cells;
    const int count = static_cast<int>(cells.size());
    if (at.column < 0 || at.column >= count) return;
    int from = at.column, to = from;
    while (from > 0 && IsOfWord(cells[static_cast<size_t>(from - 1)])) --from;
    while (to < count && IsOfWord(cells[static_cast<size_t>(to)])) ++to;
    if (to > from) shell.from = Place{at.row, from}, shell.to = {at.row, to};
}

/// For a program that asked for the mouse, such as an editor of text or a list to click on. With Shift it stays with the
/// terminal, to select, as in VS Code. @ref Dickey, Moy "XTerm Control Sequences", "Extended coordinates", 1006
void SendMouse(Shell& shell, ImVec2 origin, ImVec2 cell) {
    const ImGuiIO& io = ImGui::GetIO();
    int& held = shell.heldButton;
    ImVec2& last = shell.lastMouse;
    const float top = origin.y + static_cast<float>(shell.screen.Count() - static_cast<size_t>(shell.screen.Rows())) * cell.y;
    const ImVec2 at(std::clamp(ImFloor((io.MousePos.x - origin.x) / cell.x), 0.0f, static_cast<float>(shell.screen.Columns() - 1)), std::clamp(ImFloor((io.MousePos.y - top) / cell.y), 0.0f, static_cast<float>(shell.screen.Rows() - 1)));
    std::string text;
    const auto say = [&](int what, char end) { text += std::format("\x1b[<{};{};{}{}", what + (io.KeyAlt ? 8 : 0) + (io.KeyCtrl ? 16 : 0), static_cast<int>(at.x) + 1, static_cast<int>(at.y) + 1, end); };
    constexpr int kCodes[] = {0, 2, 1}; // left, right and middle, as ImGui counts them
    const bool isHovered = ImGui::IsWindowHovered();
    const bool hasMoved = at.x != last.x || at.y != last.y;
    last = at;
    if (hasMoved && ((held >= 0 && shell.screen.MouseWanted() >= 1002) || (isHovered && held < 0 && shell.screen.MouseWanted() == 1003))) say(32 + (held >= 0 ? kCodes[held] : 3), 'M');
    for (int button = 0; button < 3; ++button) {
        if (isHovered && ImGui::IsMouseClicked(button)) say(kCodes[button], 'M'), held = button;
        if (held == button && ImGui::IsMouseReleased(button)) say(kCodes[button], 'm'), held = -1;
    }
    if (isHovered && io.MouseWheel != 0) say(io.MouseWheel > 0 ? 64 : 65, 'M');
    shell.console.Write(text);
}

/// Underlines what the mouse is on when it can be opened, and opens it with Ctrl and a click.
bool TakeLink(App& app, const Shell& shell, ImVec2 origin, ImVec2 cell) {
    const ImGuiIO& io = ImGui::GetIO();
    const float column = (io.MousePos.x - origin.x) / cell.x, row = (io.MousePos.y - origin.y) / cell.y;
    if (!ImGui::IsWindowHovered() || ImGui::IsMouseDragging(ImGuiMouseButton_Left) || column < 0 || row < 0) return false;
    const std::optional<TerminalLink> link = LinkAt(shell.screen, {shell.screen.Forgotten() + static_cast<size_t>(row), static_cast<int>(column)}, StartFolder(app));
    if (!link) return false;
    const auto& [from, to] = link->range;
    for (size_t each = from.row; each <= to.row; ++each) {
        const float y = origin.y + static_cast<float>(each - shell.screen.Forgotten() + 1) * cell.y - 2;
        const int start = each == from.row ? from.column : 0, end = each == to.row ? to.column : shell.screen.Columns();
        ImGui::GetWindowDrawList()->AddRectFilled({origin.x + static_cast<float>(start) * cell.x, y}, {origin.x + static_cast<float>(end) * cell.x, y + 1}, color::kText);
    }
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("Ctrl+click to open");
    if (!io.KeyCtrl) return false;
    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return false;
    OpenLink(app, link->target);
    return true;
}

} // namespace

std::string SelectedText(const Shell& shell) {
    if (!shell.from) return "";
    const auto [first, last] = std::minmax(*shell.from, shell.to);
    std::string text;
    for (size_t row = first.row; row <= last.row && row >= shell.screen.Forgotten() && row - shell.screen.Forgotten() < shell.screen.Count(); ++row) {
        const TerminalRow& cells = shell.screen.Row(row - shell.screen.Forgotten());
        const int start = row == first.row ? first.column : 0, end = row == last.row ? last.column : static_cast<int>(cells.cells.size());
        std::string line;
        for (int column = start; column < std::min(end, static_cast<int>(cells.cells.size())); ++column) {
            const TerminalCell& cell = cells.cells[static_cast<size_t>(column)];
            if (cell.isContinued) continue;
            char letter[5] = {};
            ImTextCharToUtf8(letter, cell.letter);
            line += letter;
        }
        if (!cells.isWrapped || row == last.row) line.erase(line.find_last_not_of(' ') + 1);
        text += line;
        if (row != last.row && !cells.isWrapped) text += "\n";
    }
    return text;
}

/// Asks before the shell runs lines that were only pasted, as VS Code does.
void AskPaste() {
    Terminals& all = All();
    if (all.paste.empty()) return;
    constexpr const char* kTitle = "Paste more than one line?";
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(kPasteWidth), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool pastes = false, stays = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        Muted("The shell runs each line as soon as it comes:");
        size_t from = 0;
        int shown = 0;
        for (; from < all.paste.size() && shown < kPasteLines; ++shown) {
            const size_t end = std::min(all.paste.find('\r', from), all.paste.size());
            ImGui::TextUnformatted(all.paste.data() + from, all.paste.data() + end);
            from = end + 1;
        }
        if (from < all.paste.size()) Muted(std::format("and {} more", std::ranges::count(all.paste.substr(from), '\r') + (all.paste.back() == '\r' ? 0 : 1)).c_str());
        ImGui::Spacing();
        pastes = TextButton(icon::kSquareTerminal, "Paste", true) || ImGui::Shortcut(ImGuiKey_Enter);
        ImGui::SameLine();
        if (TextButton(icon::kMinus, "Paste as one line")) std::ranges::replace(all.paste, '\r', ' '), pastes = true;
        ImGui::SameLine();
        stays = TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
        if (pastes || stays) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (!pastes && !stays) return;
    const std::string text = std::exchange(all.paste, {});
    const auto shell = std::ranges::find(all.shells, all.pastesTo, &Shell::id);
    if (pastes && shell != all.shells.end()) shell->console.Write(text);
    all.wantsFocus = true;
}

void OpenFind() { All().isFinding = All().wantsFindFocus = true; }

void TakeKeys(Shell& shell) {
    ImGuiIO& io = ImGui::GetIO();
    ImGui::GetCurrentContext()->WantTextInputNextFrame = 1; // plain letters are text here, not shortcuts
    ImGui::SetNextFrameWantCaptureKeyboard(true);
    All().keysFrame = ImGui::GetFrameCount();
    std::string sent;
    const bool isPlainCtrl = io.KeyCtrl && !io.KeyAlt && !io.KeySuper; // Ctrl and Alt together are AltGr, which makes letters
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (ScrollsWithKeys(shell) || MovesBeside(shell)) return;
    const bool finds = isPlainCtrl && !io.KeyShift && pressed(ImGuiKey_F) && !shell.screen.IsFullScreen(); // vim and less have their own
    if (finds) OpenFind();
    else if (isPlainCtrl) {
        const bool copies = pressed(ImGuiKey_C) && (io.KeyShift || shell.from);
        if (copies) Copy(shell);
        else if (pressed(ImGuiKey_V)) Paste(shell);
        else
            for (int letter = 0; letter < 26 && !io.KeyShift; ++letter) {
                const auto key = static_cast<ImGuiKey>(ImGuiKey_A + letter);
                if (key != ImGuiKey_V && pressed(key) && !PassesTerminal("", ImGuiMod_Ctrl | key)) sent += static_cast<char>(letter + 1);
            }
    }
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key)
        if (pressed(static_cast<ImGuiKey>(key)) && !(isPlainCtrl && key == ImGuiKey_Tab) && !IsShortcut(io.KeyMods | key)) sent += SequenceOf(static_cast<ImGuiKey>(key), shell.screen.HasApplicationKeys());
    for (const ImWchar letter : io.InputQueueCharacters) {
        if (letter < 32 || letter == 127 || isPlainCtrl) continue;
        char text[5] = {};
        ImTextCharToUtf8(text, letter);
        sent += (io.KeyAlt && !io.KeyCtrl ? "\x1b" : "") + std::string(text);
    }
    io.InputQueueCharacters.resize(0);
    if (sent.empty()) return;
    shell.notice.clear();
    shell.from.reset();
    shell.followsEnd = true;
    shell.console.Write(sent);
}

void TakeMouse(App& app, Shell& shell, ImVec2 origin, ImVec2 cell) {
    const ImGuiIO& io = ImGui::GetIO();
    if (shell.screen.MouseWanted() && !io.KeyShift && shell.problem.empty()) return SendMouse(shell, origin, cell);
    const float row = std::clamp((io.MousePos.y - origin.y) / cell.y, 0.0f, static_cast<float>(shell.screen.Count() - 1));
    const Place at{shell.screen.Forgotten() + static_cast<size_t>(row), std::clamp(static_cast<int>(std::lround((io.MousePos.x - origin.x) / cell.x)), 0, shell.screen.Columns())};
    std::optional<Place>& pressed = shell.pressed;
    const bool isHovered = ImGui::IsWindowHovered();
    if (isHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (TakeLink(app, shell, origin, cell)) return;
    if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        shell.from.reset();
        pressed = at;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) SelectWord(shell, {at.row, static_cast<int>((io.MousePos.x - origin.x) / cell.x)}), pressed.reset();
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pressed.reset();
    if (pressed && (at != *pressed || shell.from)) {
        shell.from = *pressed, shell.to = at;
        if (io.MousePos.y < ImGui::GetWindowPos().y) ImGui::SetScrollY(ImGui::GetScrollY() - cell.y), shell.followsEnd = false;
        if (io.MousePos.y > ImGui::GetWindowPos().y + ImGui::GetWindowHeight()) ImGui::SetScrollY(ImGui::GetScrollY() + cell.y);
    }
    if (isHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !Copy(shell)) Paste(shell);
    if (!isHovered || io.MouseWheel == 0) return;
    if (shell.screen.IsFullScreen()) { // it has no past, so the wheel moves the text of the program
        for (int i = 0; i < kWheelRows; ++i) shell.console.Write(io.MouseWheel > 0 ? "\x1b[A" : "\x1b[B");
        return;
    }
    ImGui::SetScrollY(ImGui::GetScrollY() - std::round(io.MouseWheel) * kWheelRows * cell.y);
    shell.followsEnd = false;
}

} // namespace next
