#include "code/code_view.h"
#include "code/code_view_parts.h"
#include "settings/settings.h"
#include <algorithm>
#include <cmath>
#include <imgui_internal.h>

namespace next {

void CodeView::MoveIn(const Row& row, int columns, bool extend) {
    m_buffer.MoveTo(PlaceIn(row, columns), extend);
    m_buffer.isAtRowEnd = !row.isLast && m_buffer.cursor.column == row.end;
}

Caret CodeView::Lower(const Caret& caret, int rows) const {
    const Row row = RowAt(RowOf(caret)), goal = RowAt(std::clamp(row.number + rows, 0, m_folds.Rows() - 1));
    const bool isWrapped = m_folds.IsWrapped(); // only then by columns of the screen
    const int columns = caret.wantedColumn >= 0 ? caret.wantedColumn : isWrapped ? ColumnsTo(row, caret.cursor.column) : caret.cursor.column;
    const Position place = isWrapped ? PlaceIn(goal, columns) : m_buffer.Clamp({goal.line, columns});
    return {place, place, columns, !goal.isLast && place.column == goal.end};
}

void CodeView::MoveByRows(int rows, bool extend) {
    m_buffer.ForEach([&] {
        const Caret to = Lower({m_buffer.cursor, m_buffer.anchor, m_buffer.wantedColumn, m_buffer.isAtRowEnd}, rows);
        m_buffer.MoveTo(to.cursor, extend);
        m_buffer.wantedColumn = to.wantedColumn;
        m_buffer.isAtRowEnd = to.isAtRowEnd;
    });
}

void CodeView::AddCursors(int direction) {
    Refresh(); // another command of this frame can have changed the text
    if (m_folds.IsWrapped()) PushFace(); // it measures the letters
    std::vector<Caret> carets = m_buffer.Carets();
    for (size_t i = 0, count = carets.size(); i < count && carets.size() < TextBuffer::kMostCarets; ++i) {
        const Caret from = carets[i];
        Caret added = Lower(from, direction);
        if (from.HasSelection()) added.anchor = Lower({from.anchor, from.anchor}, direction).cursor;
        carets.push_back(added);
    }
    if (m_folds.IsWrapped()) ImGui::PopFont();
    m_buffer.SetCarets(carets);
}

void CodeView::MoveToSide(bool isEnd, bool extend) {
    m_buffer.ForEach([&] {
        const Row row = RowAt(CursorRow());
        const int side = isEnd ? row.end : row.start;
        if (m_buffer.cursor.column == side || (isEnd ? row.isLast : row.start == 0)) return m_buffer.Move(isEnd ? Movement::LineEnd : Movement::LineStart, extend);
        m_buffer.MoveTo({row.line, side}, extend);
        m_buffer.isAtRowEnd = isEnd;
    });
}

// ─── Input ──────────────────────────────────────────────────────────────────

void CodeView::HandleKeys(int page) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl, shift = io.KeyShift;
    if (io.KeyAlt && !ctrl) return HandleFindKeys(); // the others are of commands
    if (HandleSuggestionKeys()) return;
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (pressed(ImGuiKey_LeftArrow)) m_buffer.Move(ctrl ? Movement::WordLeft : Movement::Left, shift);
    if (pressed(ImGuiKey_RightArrow)) m_buffer.Move(ctrl ? Movement::WordRight : Movement::Right, shift);
    if (pressed(ImGuiKey_UpArrow) && !ctrl) MoveByRows(-1, shift);
    if (pressed(ImGuiKey_DownArrow) && !ctrl) MoveByRows(1, shift);
    if (pressed(ImGuiKey_PageUp)) MoveByRows(-page, shift);
    if (pressed(ImGuiKey_PageDown)) MoveByRows(page, shift);
    if (pressed(ImGuiKey_Home)) {
        if (ctrl) m_buffer.Move(Movement::Start, shift);
        else MoveToSide(false, shift);
    }
    if (pressed(ImGuiKey_End)) {
        if (ctrl) m_buffer.Move(Movement::End, shift);
        else MoveToSide(true, shift);
    }
    if (pressed(ImGuiKey_Escape)) {
        if (!m_buffer.Others().empty()) m_buffer.KeepFirst();
        else if (m_finding) CloseFind();
    }
    if (pressed(ImGuiKey_F3)) Step(shift ? -1 : 1);
    HandleEditingKeys();
    if (ctrl && !io.KeyAlt) HandleClipboard(); // both together make letters on many keyboards
}

void CodeView::HandleEditingKeys() {
    const ImGuiIO& io = ImGui::GetIO();
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (!io.KeyCtrl && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))) m_buffer.NewLine();
    if (pressed(ImGuiKey_Backspace)) m_buffer.Erase(false, io.KeyCtrl), m_typed = !m_suggestions.empty();
    if (pressed(ImGuiKey_Delete)) m_buffer.Erase(true, io.KeyCtrl);
    if (!pressed(ImGuiKey_Tab) || io.KeyCtrl) return;
    if (io.KeyShift) m_buffer.Indent(true);
    else if (std::ranges::any_of(m_buffer.Carets(), [](const Caret& caret) { return caret.cursor.line != caret.anchor.line; })) m_buffer.Indent(false);
    else m_buffer.ForEach([&] { m_buffer.Type(std::string(static_cast<size_t>(IndentSize() - m_buffer.cursor.column % IndentSize()), ' ')); });
}

void CodeView::HandleClipboard() {
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (pressed(ImGuiKey_A)) m_buffer.SelectAll();
    const bool cuts = pressed(ImGuiKey_X);
    if (cuts || pressed(ImGuiKey_C)) ImGui::SetClipboardText(m_buffer.CopiedText().c_str());
    if (cuts) m_buffer.Cut();
    if (pressed(ImGuiKey_V))
        if (const char* text = ImGui::GetClipboardText()) m_buffer.Paste(text);
    if (pressed(ImGuiKey_Space)) m_typed = m_wantsSuggestions = true;
}

/// Types a letter. Brackets and quotes get what closes them, or go around the selection, when that is right at every cursor.
void CodeView::TypeLetter(std::string_view letter) {
    constexpr std::string_view kOpen = "([{\"'`", kClose = ")]}\"'`", kQuotes = "\"'`";
    const size_t known = letter.size() == 1 ? kOpen.find(letter) : std::string_view::npos;
    if (!GetSettings().On("code.auto-close")) return m_buffer.Type(letter);
    if (letter.size() == 1 && m_buffer.TypeOver(letter.front())) return;
    if (known == std::string_view::npos) return m_buffer.Type(letter);
    const std::vector<Caret> carets = m_buffer.Carets();
    if (std::ranges::any_of(carets, &Caret::HasSelection)) {
        const auto canStay = [&](const Caret& caret) {
            const std::string selected = m_buffer.TextBetween(caret.Start(), caret.End());
            const bool isOtherQuote = selected.size() == 1 && kQuotes.contains(selected) && kQuotes.contains(letter);
            return !isOtherQuote && selected.find_first_not_of(" \n") != std::string::npos;
        };
        return std::ranges::all_of(carets, canStay) ? m_buffer.Surround(letter.front(), kClose[known]) : m_buffer.Type(letter);
    }
    Refresh(); // the letters before this one can be of the same frame
    const auto closingAt = [&](const Caret& caret) {
        const Position at = caret.cursor;
        ReadUpTo(at.line);
        const LineState state = Index(at.line) < m_states.size() ? m_states[Index(at.line)] : LineState();
        return ClosingOf(m_language, m_buffer.Lines()[Index(at.line)], Index(at.column), state, letter.front());
    };
    const std::string_view closing = closingAt(carets.front());
    if (closing.empty() || !std::ranges::all_of(carets, [&](const Caret& caret) { return closingAt(caret) == closing; })) m_buffer.Type(letter);
    else m_buffer.TypePair(letter.front(), closing);
}

void CodeView::HandleText() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && !io.KeyAlt) return;
    for (const ImWchar letter : io.InputQueueCharacters) {
        if (letter < 32 || letter == 127) continue;
        char text[5] = {};
        ImTextCharToUtf8(text, letter);
        TypeLetter(text);
        m_letter = text;
        m_typed = letter == '.' || letter == '_' || letter > 127 || std::isalnum(static_cast<int>(letter));
    }
    io.InputQueueCharacters.resize(0);
}

CodeView::Row CodeView::Under(const Layout& layout, ImVec2 mouse) const {
    return RowAt(std::clamp(layout.firstRow + static_cast<int>(std::floor((mouse.y - layout.origin.y) / layout.cell.y)), 0, m_folds.Rows() - 1));
}

/// A closed block goes with its first line.
void CodeView::SelectLinesAt(int line) {
    const next::Fold* fold = m_folds.At(line);
    if (!fold || !fold->isClosed) return m_buffer.SelectLineAt(line);
    m_buffer.SelectLineAt(fold->last);
    m_buffer.anchor = {line, 0};
    if (m_buffer.cursor.line == fold->last) std::swap(m_buffer.cursor, m_buffer.anchor); // the end of the text is hidden, and the cursor would open it
}

void CodeView::HandleMouse(const Layout& layout) {
    const ImVec2 mouse = ImGui::GetMousePos();
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    const bool isInside = ImGui::IsWindowHovered() && window->InnerRect.Contains(mouse);
    const bool isOverText = mouse.x > ImGui::GetWindowPos().x + layout.gutter - Px(kGutterEnd);
    if (isInside && isOverText && !m_isOverButton) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    const Row row = Under(layout, mouse);
    const int columns = static_cast<int>(std::lround((mouse.x - layout.origin.x) / layout.cell.x));
    if (std::exchange(m_mouseRevision, m_buffer.Revision()) != m_buffer.Revision()) m_kept.clear(), m_columnFrom.reset();
    const float columnsToMouse = (mouse.x - layout.origin.x) / layout.cell.x;
    const bool isInRow = mouse.y >= layout.Top(row.number) && mouse.y < layout.Top(row.number) + layout.cell.y;
    FollowMouse(isInside && isOverText && isInRow && !m_isOverButton ? WordUnder(row, columnsToMouse) : std::nullopt);
    if (GoesByClick()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (isInside && !m_isOverButton && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (GoesByClick()) m_buffer.MoveTo(PlaceIn(row, columns), false), AskAtCursor(CodeQuestion::Kind::Definition);
        else Click(row, columns, isOverText);
        CloseSuggestions();
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_dragging = false;
    if (!m_dragging || !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) return;
    Drag(row, columns);
    if (!window->InnerRect.Contains(mouse)) m_followCursor = true;
}

/// With Alt it is for one more cursor, or takes the one away that is there, and with Shift and Alt for a column.
void CodeView::Click(const Row& row, int columns, bool isOverText) {
    const ImGuiIO& io = ImGui::GetIO();
    const int clicks = ImGui::GetMouseClickedCount(ImGuiMouseButton_Left);
    m_dragging = clicks == 1;
    m_columnFrom.reset();
    if (io.KeyAlt && io.KeyShift && isOverText) {
        m_columnFrom = m_buffer.anchor;
        m_dragging = true;
        return SelectColumn(row, columns);
    }
    if (!io.KeyAlt) m_kept.clear();
    else if (clicks == 1) m_kept = m_buffer.Carets();
    if (io.KeyAlt && isOverText && clicks == 1) {
        m_buffer.ToggleCaret(PlaceIn(row, columns));
        m_dragging = m_buffer.Others().size() == m_kept.size();
        if (!m_dragging) return void(m_kept = m_buffer.Carets()); // nothing was added
    }
    if (!isOverText || clicks == 3) SelectLinesAt(row.line);
    else if (clicks == 2) m_buffer.SelectWordAt(PlaceIn(row, columns));
    else MoveIn(row, columns, io.KeyShift);
    m_dragAnchor = m_buffer.anchor;
    AddKept();
}

void CodeView::Drag(const Row& row, int columns) {
    if (m_columnFrom) return SelectColumn(row, columns);
    if (!m_kept.empty()) m_buffer.MoveTo(m_dragAnchor, false);
    MoveIn(row, columns, true);
    AddKept();
}

void CodeView::AddKept() {
    if (m_kept.empty()) return;
    std::vector<Caret> carets = m_kept;
    carets.push_back({m_buffer.cursor, m_buffer.anchor, -1, m_buffer.isAtRowEnd});
    m_buffer.SetCarets(carets);
}

/// A row that ends before the column is left out, but not when that would leave none, or when the column has no width.
void CodeView::SelectColumn(const Row& row, int columns) {
    constexpr int kMost = static_cast<int>(TextBuffer::kMostCarets);
    const Row first = RowAt(RowOf(*m_columnFrom, false));
    const int from = ColumnsTo(first, m_columnFrom->column), left = std::min(from, columns);
    const int step = row.number < first.number ? -1 : 1, count = std::min(std::abs(row.number - first.number) + 1, kMost);
    std::vector<Caret> all, reached;
    for (int i = 0; i < count; ++i) {
        const Row at = RowAt(first.number + i * step);
        const Position cursor = PlaceIn(at, columns), anchor = PlaceIn(at, from);
        all.push_back({cursor, anchor, -1, !at.isLast && cursor.column == at.end});
        if (from == columns || ColumnsTo(at, std::max(cursor, anchor).column) >= left) reached.push_back(all.back());
    }
    m_buffer.SetCarets(reached.empty() ? all : reached);
}

void CodeView::HandleInput(int page) {
    if (ImGui::IsWindowFocused()) {
        m_frameWithKeys = ImGui::GetFrameCount();
        ImGui::GetCurrentContext()->WantTextInputNextFrame = 1; // plain letters are text here, not shortcuts
        ImGui::SetNextFrameWantCaptureKeyboard(true);
        const int before = m_buffer.Revision();
        HandleKeys(page);
        HandleText();
        if (HasMoved() || before != m_buffer.Revision()) {
            m_followCursor = true;
            m_blinkStart = ImGui::GetTime();
        }
        FollowTyping(HasMoved());
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        CloseSuggestions(), CloseSignature();
    }
}

} // namespace next
