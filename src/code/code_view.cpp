#include "code/code_view.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

constexpr float kMinimapWidth = 84;
constexpr float kMinimapLine = 3;
constexpr float kMinimapLetter = 0.9f;
constexpr float kFindWidth = 524;
constexpr float kFindCount = 90;
constexpr int kFindMoved = 5; // buttons that go under the field in a narrow box: the options and the steps
constexpr size_t kMostTokens = 4000;
/// Up to here a frame finds what can be closed. A longer text is read in another thread, after a rest.
constexpr size_t kFoldsInFrame = 500;
constexpr int kMostLeads = 5;
/// Letters that are read for the pairs of the brackets at the cursors, about 4 ms. A bracket without its pair would read all the text.
constexpr int kLettersForPairs = 4000000;
/// Room under the last row, to see that the text ends there.
constexpr int kRowsAfter = 4;
constexpr double kFoldRest = 0.3; // seconds
/// When wrapping all lines takes longer than this, it waits until the width has rested for so many seconds.
constexpr std::chrono::milliseconds kQuickWrap{4};
constexpr double kWidthRest = 0.15;
/// From the text to the left: the arrow of a block, the mark of git and the number.
constexpr float kNumberRoom = 48;
constexpr float kNumberEnd = 32;
constexpr float kMarkStart = 26;
constexpr float kArrowStart = 21;
constexpr float kGutterEnd = 4;
/// The options of code.whitespace, in their order.
enum SpacesShown { kNoSpaces, kSelectedSpaces };
/// What a frame gives to read lines that are not read yet.
constexpr std::chrono::milliseconds kReadTime{4};

// Colors of the theme "Dark 2026" of VS Code.
constexpr ImU32 kCurrentLine = IM_COL32(36, 37, 38, 255);
constexpr ImU32 kSelected = IM_COL32(39, 103, 130, 221);
constexpr ImU32 kMatch = IM_COL32(39, 103, 130, 128);
constexpr ImU32 kPart = IM_COL32(58, 61, 65, 102);
constexpr ImU32 kBracket = IM_COL32(57, 148, 188, 85);
constexpr ImU32 kLineNumber = IM_COL32(133, 136, 137, 255);
constexpr ImU32 kCurrentNumber = IM_COL32(187, 190, 191, 255);
constexpr ImU32 kGuide = IM_COL32(131, 132, 133, 77);
constexpr ImU32 kCursorGuide = IM_COL32(131, 132, 133, 160);
constexpr ImU32 kSpace = IM_COL32(227, 228, 226, 120);
constexpr ImU32 kWidget = IM_COL32(32, 33, 34, 255);

size_t Index(int value) { return static_cast<size_t>(value); }
int EndOfToken(const Token& token) { return token.start + token.length; }

/// The face of the code in its own size, whatever the size of the rest.
void PushFace() { PushText(GetFonts().mono, GetSettings().Number("code.text-size") / ImGui::GetStyle().FontScaleMain); }

bool IsContinuation(char letter) { return (static_cast<unsigned char>(letter) & 0xC0) == 0x80; }

/// The columns of the letter that begins at `at`: two for an emoji, none for what only joins or changes others. Only while the
/// face of the code is the one in use.
int ColumnsOf(std::string_view text, size_t at) {
    constexpr unsigned char kThreeBytes = 0xE0; // no letter with fewer is wide
    if (static_cast<unsigned char>(text[at]) < kThreeBytes) return 1;
    unsigned int letter = 0;
    ImTextCharFromUtf8(&letter, text.data() + at, text.data() + text.size());
    ImFontBaked* face = ImGui::GetFontBaked();
    return static_cast<int>(std::lround(face->GetCharAdvance(static_cast<ImWchar>(letter)) / face->GetCharAdvance('0')));
}

/// Moves `at` over a number of columns, and not past the end nor into the parts of one letter. Returns how many there were.
int Skip(std::string_view text, size_t& at, size_t end, int columns) {
    int skipped = 0;
    while (at < end) {
        const int next = ColumnsOf(text, at);
        if (skipped >= columns && next > 0) break;
        skipped += next;
        do ++at;
        while (at < end && IsContinuation(text[at]));
    }
    return skipped;
}

} // namespace

void CodeView::GoTo(int line) {
    m_buffer.MoveTo({line - 1, 0}, false);
    m_centersCursor = true;
    m_wantsFocus = true;
}

float CodeView::FirstLine() const { return m_wantedLine >= 0 ? m_wantedLine : LineOf(m_scrollY); }

// ─── Colors ─────────────────────────────────────────────────────────────────

/// What is known about the text, made again only from the line that changed.
void CodeView::Refresh() {
    const std::vector<std::string>& lines = m_buffer.Lines();
    const ChangedLines changed = m_buffer.TakeChanged();
    const size_t first = Index(changed.first);
    if (first < lines.size()) {
        m_states.resize(std::min(m_states.size(), first + 1));
        m_tokens.clear();
        m_tabStarts.clear();
        m_longest = std::ranges::max(lines, {}, &std::string::size).size();
    }
    if (m_tokens.size() > kMostTokens) m_tokens.clear();
    if (m_tabStarts.size() > kMostTokens) m_tabStarts.clear();
    m_find.Ask(m_finding ? m_query : TextQuery{});
    m_find.Follow(changed);
    if (m_folds.IsWrapped()) PushFace(); // it measures the letters of the lines that changed
    m_folds.Follow(changed, static_cast<int>(lines.size()));
    if (m_folds.IsWrapped()) ImGui::PopFont();
    FindFoldsOfText(first < lines.size());
    if (!m_find.IsWorking() && std::exchange(m_wantsFirst, false)) Step(0);
}

void CodeView::ReadUpTo(int line) {
    constexpr size_t kBetweenLooks = 64;
    const auto start = std::chrono::steady_clock::now();
    while (m_states.size() <= Index(line)) {
        LineState state = m_states.back();
        TokenizeLine(m_language, m_buffer.Lines()[m_states.size() - 1], state);
        m_states.push_back(state);
        if (m_states.size() % kBetweenLooks == 0 && std::chrono::steady_clock::now() - start > kReadTime) return;
    }
}

const std::vector<Token>& CodeView::TokensOf(int line) {
    const std::string& text = m_buffer.Lines()[Index(line)];
    if (Index(line) >= m_states.size()) { // not read yet, so without colors for a moment
        static std::vector<Token> plain;
        plain = {{0, static_cast<int>(text.size()), TokenKind::Text}};
        return plain;
    }
    const auto [slot, isNew] = m_tokens.try_emplace(line);
    LineState state = m_states[Index(line)];
    if (isNew) slot->second = TokenizeLine(m_language, text, state);
    return slot->second;
}

// ─── Folds ──────────────────────────────────────────────────────────────────

void CodeView::FindFoldsOfText(bool hasChanged) {
    if (hasChanged) m_areFoldsOld = true, m_changedAt = ImGui::GetTime(), m_findingFolds.Drop();
    if (std::optional<std::vector<next::Fold>> found = m_findingFolds.Take()) m_folds.Take(std::move(*found));
    if (!m_areFoldsOld) return;
    const std::vector<std::string>& lines = m_buffer.Lines();
    if (lines.size() <= kFoldsInFrame) return FindFoldsNow();
    if (ImGui::GetTime() - m_changedAt < kFoldRest) return;
    m_areFoldsOld = false;
    m_findingFolds.Start([&language = m_language, lines] { return FindFolds(language, lines); });
}

void CodeView::FindFoldsNow() {
    if (!m_areFoldsOld && !m_findingFolds.IsWorking()) return;
    m_areFoldsOld = false;
    m_findingFolds.Drop();
    m_folds.Take(FindFolds(m_language, m_buffer.Lines()));
}

void CodeView::KeepPlace(float firstLine) {
    m_wantedLine = firstLine;
    if (std::ranges::any_of(m_buffer.Others(), [&](const Caret& caret) { return m_folds.Hides(caret.cursor.line); })) m_buffer.KeepFirst();
    if (!m_folds.Hides(m_buffer.cursor.line)) return;
    const int line = m_folds.LineAt(m_folds.RowOf(m_buffer.cursor.line));
    m_buffer.MoveTo({line, static_cast<int>(m_buffer.Lines()[Index(line)].size())}, false);
    if (const float top = static_cast<float>(CursorRow()) * LineHeight() - ScrollOf(firstLine); top < LeadRoom(ScrollOf(firstLine)) || top + LineHeight() > m_viewHeight) m_centersCursor = true;
}

void CodeView::SetFold(int line, bool isClosed) {
    const float first = FirstLine();
    m_folds.Set(line, isClosed);
    KeepPlace(first);
}

void CodeView::Fold(bool isClosed) {
    Refresh();
    FindFoldsNow();
    if (const next::Fold* around = m_folds.Around(m_buffer.cursor.line, !isClosed)) SetFold(around->first, isClosed);
}

void CodeView::FoldAll(bool isClosed) {
    Refresh();
    FindFoldsNow();
    const float first = FirstLine();
    m_folds.SetAll(isClosed);
    KeepPlace(first);
}

float CodeView::ScrollOf(float line) const {
    const float whole = std::floor(line);
    return (static_cast<float>(m_folds.RowOf(static_cast<int>(whole))) + (line - whole) * static_cast<float>(m_folds.RowsOf(static_cast<int>(whole)))) * LineHeight();
}

float CodeView::LineOf(float scroll) const {
    const float row = scroll / LineHeight();
    const int line = m_folds.LineAt(static_cast<int>(std::floor(row)));
    return static_cast<float>(line) + (row - static_cast<float>(m_folds.RowOf(line))) / static_cast<float>(m_folds.RowsOf(line));
}

/// A quarter of the height at most: with large letters the text needs the room.
int CodeView::MostLeads() const { return GetSettings().On("code.sticky-scroll") ? std::min(kMostLeads, static_cast<int>(m_viewHeight / LineHeight()) / 4) : 0; }

float CodeView::LeadRoom(float scroll) const {
    const std::vector<Folds::Lead> leads = m_folds.Leads(std::max(0.0f, scroll) / LineHeight(), MostLeads());
    return leads.empty() ? 0 : (leads.back().row + 1) * LineHeight();
}

int CodeView::HeadOf(int line) const {
    const std::string& text = m_buffer.Lines()[Index(line)];
    const bool isAlone = text.find_last_not_of(' ') == text.find_first_not_of(' ');
    return isAlone && line > 0 && m_buffer.Lines()[Index(line - 1)].find_first_not_of(' ') != std::string::npos ? line - 1 : line;
}

// ─── Rows ───────────────────────────────────────────────────────────────────

CodeView::Layout CodeView::Measured() const {
    Layout layout;
    layout.cell = {ImGui::CalcTextSize("MMMMMMMMMM").x / 10, LineHeight()};
    layout.gutter = layout.cell.x * static_cast<float>(std::max<size_t>(std::to_string(m_buffer.Lines().size()).size(), 3)) + Px(kNumberRoom);
    return layout;
}

void CodeView::Wrap(float width) {
    if (!GetSettings().On("code.word-wrap")) {
        if (std::exchange(m_columns, 0) == 0) return;
        m_folds.Wrap(nullptr);
        m_buffer.wantedColumn = -1; // it was one of the screen
    } else {
        PushFace();
        const Layout layout = Measured();
        const int columns = std::max(1, static_cast<int>((width - ImGui::GetStyle().ScrollbarSize - layout.gutter - Px(2)) / layout.cell.x) - 1); // the cursor has room after the last one
        const double now = ImGui::GetTime();
        if (std::exchange(m_nextColumns, columns) != columns) m_resizedAt = now;
        const bool waits = m_columns > 0 && m_isWrapSlow && now - m_resizedAt < kWidthRest;
        const bool wraps = columns != m_columns && !waits;
        if (wraps) {
            if (std::exchange(m_columns, columns) == 0) m_buffer.wantedColumn = -1; // it was one of the text
            const auto start = std::chrono::steady_clock::now();
            m_folds.Wrap([this](int line) { return BreaksOf(m_buffer.Lines()[Index(line)], m_columns, ColumnsOf); });
            m_isWrapSlow = std::chrono::steady_clock::now() - start > kQuickWrap;
        }
        ImGui::PopFont();
        if (!wraps) return;
    }
    ImGui::SetNextWindowContentSize({0, static_cast<float>(m_folds.Rows() + kRowsAfter) * LineHeight()}); // the size of before would hold the scroll back
    ImGui::SetNextWindowScroll({0, ScrollOf(m_topLine)});
}

CodeView::Row CodeView::PartAt(int line, int part) const {
    line = std::min(line, static_cast<int>(m_buffer.Lines().size()) - 1); // a key of this frame can have made the text shorter
    const std::string& text = m_buffer.Lines()[Index(line)];
    const int size = static_cast<int>(text.size());
    Row row{m_folds.RowOf(line), line, 0, size};
    if (const int last = m_folds.RowsOf(line) - 1; last > 0) {
        part = std::min(part, last);
        row.number += part;
        row.start = std::min(m_folds.StartOf(line, part), size);
        row.isLast = part == last;
        if (!row.isLast) row.end = std::min(m_folds.StartOf(line, part + 1), size);
        if (part > 0) row.hang = HangOf(text, m_columns);
    }
    return row;
}

CodeView::Row CodeView::RowAt(int number) const {
    const int line = m_folds.LineAt(number);
    return PartAt(line, number - m_folds.RowOf(line));
}

int CodeView::RowOf(Position place, bool isAtRowEnd) const {
    const int part = m_folds.PartOf(place);
    const bool isAtEnd = part > 0 && isAtRowEnd && m_folds.StartOf(place.line, part) == place.column;
    return m_folds.RowOf(place.line) + part - isAtEnd;
}

int CodeView::ColumnsTo(const Row& row, int letter) const {
    const std::string& text = m_buffer.Lines()[Index(row.line)];
    int columns = row.hang;
    for (size_t at = Index(row.start); at < Index(letter); ++at)
        if (!IsContinuation(text[at])) columns += ColumnsOf(text, at);
    return columns;
}

Position CodeView::PlaceIn(const Row& row, int columns) const {
    size_t letter = Index(row.start);
    Skip(m_buffer.Lines()[Index(row.line)], letter, Index(row.end), columns - row.hang);
    return {row.line, static_cast<int>(letter)};
}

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

// ─── Find ───────────────────────────────────────────────────────────────────

void CodeView::OpenFind(bool replace) {
    m_finding = m_focusFind = true;
    m_replacing = replace;
    const std::string selected = m_buffer.SelectedText();
    if (selected.empty() || selected.contains('\n')) return;
    m_query.text.clear();
    for (const char letter : selected) {
        if (m_query.isRegex && std::string_view("\\^$.|?*+()[]{}").contains(letter)) m_query.text += '\\';
        m_query.text += letter;
    }
}

void CodeView::CloseFind() {
    m_finding = m_wantsFirst = false;
    m_wantsFocus = true;
    m_find.KeepInSelection(false);
}

void CodeView::Step(int direction) {
    const TextFind::Match* match = m_find.Beside(direction);
    if (!match) return;
    m_centersCursor = true;
    const Position end = match->End();
    m_buffer.MoveTo(match->at, false);
    m_buffer.MoveTo(end, true);
}

void CodeView::ReplaceMatch() {
    m_find.Replace(m_replace);
    m_wantsFirst = true;
    Refresh();
}

void CodeView::ToggleInSelection() {
    if (!m_find.IsInSelection() && !m_buffer.HasSelection()) return;
    m_find.KeepInSelection(!m_find.IsInSelection());
    m_wantsFirst = true;
}

void CodeView::HandleFindKeys() {
    const ImGuiIO& io = ImGui::GetIO();
    if (!m_finding || !io.KeyAlt || io.KeyCtrl || io.KeyShift) return;
    const auto toggle = [&](ImGuiKey key, bool& option) {
        if (ImGui::IsKeyPressed(key, false)) option = !option, m_wantsFirst = true;
    };
    toggle(ImGuiKey_C, m_query.matchesCase);
    toggle(ImGuiKey_W, m_query.wholeWord);
    toggle(ImGuiKey_R, m_query.isRegex);
    if (ImGui::IsKeyPressed(ImGuiKey_L, false)) ToggleInSelection();
}

std::string CodeView::FindStatus() const {
    if (m_find.IsWorking()) return "Searching...";
    if (m_find.Matches().empty()) return "No results";
    const size_t selected = m_find.Selected();
    return std::format("{} of {}", selected ? std::to_string(selected) : "?", m_find.Matches().size());
}

/// The options, the count and the steps. They go on in the line of the field, or in lines of their own with `perRow` of them in each.
void CodeView::DrawFindButtons(int perRow, bool hasCount) {
    int placed = 0;
    const auto follow = [&] {
        if (!perRow || placed++ % perRow) ImGui::SameLine();
    };
    const auto toggle = [&](const char* id, const char* image, const char* tooltip, bool& option) {
        follow();
        if (IconButton(id, image, tooltip, option)) option = !option, m_wantsFirst = m_focusFind = true;
    };
    toggle("case", "Aa", "Match Case  (Alt+C)", m_query.matchesCase);
    toggle("word", icon::kWholeWord, "Match Whole Word  (Alt+W)", m_query.wholeWord);
    toggle("regex", ".*", "Use Regular Expression  (Alt+R)", m_query.isRegex);
    if (hasCount) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        const std::string status = FindStatus();
        ClippedText(status.c_str(), Px(kFindCount), m_find.Matches().empty() && !m_query.text.empty() && !m_find.IsWorking() ? color::kRed : color::kMuted);
        NameItem(status);
    }
    follow();
    if (!perRow || perRow >= kFindMoved) AlignRight(Px(perRow ? 2 * metric::kAction + metric::kGap : 4 * metric::kAction + 3 * metric::kGap));
    if (IconButton("previous", icon::kArrowUp, "Previous Match  (Shift+Enter)", false, !m_find.Matches().empty())) Step(-1);
    follow();
    if (IconButton("next", icon::kArrowDown, "Next Match  (Enter)", false, !m_find.Matches().empty())) Step(1);
}

void CodeView::DrawReplace(float width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(metric::kAction + metric::kGap));
    ImGui::SetNextItemWidth(width);
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, false);
    ImGui::InputTextWithHint("##replace", "Replace", &m_replace);
    ImGui::PopItemFlag();
    if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter)) ReplaceMatch(), ImGui::SetKeyboardFocusHere(-1);
    const bool canReplace = !m_find.Matches().empty() && !m_find.IsWorking();
    ImGui::SameLine();
    if (IconButton("replace-one", icon::kCornerDownRight, "Replace  (Enter)", false, canReplace)) ReplaceMatch();
    ImGui::SameLine();
    if (IconButton("replace-all", icon::kRepeat, "Replace All", false, canReplace)) m_find.ReplaceAll(m_replace);
}

/// The box over the text, with its top right corner in `corner`.
void CodeView::DrawFind(ImVec2 corner, float room) {
    m_findRoom = 0;
    if (!m_finding) return;
    constexpr int kButtons = 8; // of the first row: three options, the ones at the two sides
    constexpr float kLeastField = 60;
    const std::string problem = m_find.Problem();
    const float width = std::min(Px(kFindWidth), room), padding = Px(metric::kGap);
    const float inner = width - padding * 2, button = Px(metric::kAction + metric::kGap);
    const float beside = inner - button * kButtons - padding - Px(kFindCount); // for the field, with all in one line
    const bool isNarrow = beside < Px(kLeastField);
    const float field = std::max(1.0f, isNarrow ? inner - button * 3 : beside);
    const int perRow = std::max(1, static_cast<int>((inner + padding) / button)), moved = isNarrow ? (kFindMoved + perRow - 1) / perRow : 0;
    const int rows = 1 + m_replacing + !problem.empty();
    const float height = Px(metric::kField) * static_cast<float>(rows) + Px(metric::kAction) * static_cast<float>(moved) + padding * static_cast<float>(rows + moved + 1);
    m_findRoom = height + padding * 2;
    ImGui::SetCursorScreenPos({corner.x - width, corner.y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kWidget);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(padding, padding));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kSmallCorner));
    ImGui::BeginChild("##find", {width, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    {
        const FieldRow row;
        ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true); // Tab goes from one field to the other
        const ImVec2 start = ImGui::GetCursorPos();
        ImGui::SetCursorPosY(start.y + Px(metric::kField - metric::kAction) * 0.5f); // in the middle of the field beside it
        if (IconButton("toggle-replace", m_replacing ? icon::kChevronDown : icon::kChevronRight, "Toggle Replace")) m_replacing = !m_replacing;
        ImGui::SetCursorPos({start.x + button, start.y});
        if (std::exchange(m_focusFind, false)) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(field);
        const std::string before = m_query.text;
        ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, false);
        const bool hasChanged = ImGui::InputTextWithHint("##text", "Find", &m_query.text);
        ImGui::PopItemFlag();
        const bool isActive = ImGui::IsItemFocused() || ImGui::IsItemDeactivated();
        if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_query.text = before; // Esc would bring back the text from when the field was entered
            CloseFind();
        } else if (hasChanged) {
            m_wantsFirst = true;
        }
        if (ImGui::IsWindowFocused()) HandleFindKeys();
        Refresh();
        if (isActive && ImGui::IsKeyPressed(ImGuiKey_Enter)) Step(ImGui::GetIO().KeyShift ? -1 : 1), m_focusFind = true;
        if (!isNarrow) DrawFindButtons(0, true);
        ImGui::SameLine();
        if (IconButton("in-selection", icon::kTextSelect, "Find in Selection  (Alt+L)", m_find.IsInSelection(), m_find.IsInSelection() || m_buffer.HasSelection())) ToggleInSelection(), m_focusFind = true;
        ImGui::SameLine();
        if (IconButton("close", icon::kX, "Close  (Escape)")) CloseFind();
        if (isNarrow) DrawFindButtons(perRow, inner >= button * kFindMoved + Px(kFindCount));
        if (m_replacing) DrawReplace(field);
        if (!problem.empty()) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(metric::kAction + metric::kGap));
            ImGui::AlignTextToFramePadding();
            ClippedText(problem.c_str(), ImGui::GetContentRegionAvail().x, color::kRed);
            NameItem(problem);
        }
        ImGui::PopItemFlag();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

// ─── Drawing ────────────────────────────────────────────────────────────────

void CodeView::DrawSelection(const Layout& layout, Position from, Position to, ImU32 tint) const {
    for (auto row = std::ranges::lower_bound(layout.rows, from.line, {}, &Row::line); row != layout.rows.end() && row->line <= to.line; ++row) DrawSelected(layout, *row, from, to, tint);
}

/// The part of a selection that is in a row, with a letter more where it goes on in the next line.
void CodeView::DrawSelected(const Layout& layout, const Row& row, Position from, Position to, ImU32 tint) const {
    const int first = row.line == from.line ? std::max(from.column, row.start) : row.start, last = row.line == to.line ? std::min(to.column, row.end) : row.end;
    if (first > last || (first == last && !row.isLast)) return;
    const int start = ColumnsTo(row, first), end = ColumnsTo(row, last) + (row.isLast && row.line < to.line);
    const float y = layout.Top(row.number);
    ImGui::GetWindowDrawList()->AddRectFilled({layout.origin.x + static_cast<float>(start) * layout.cell.x, y}, {layout.origin.x + static_cast<float>(end) * layout.cell.x, y + layout.cell.y}, tint);
}

void CodeView::DrawMatches(const Layout& layout) const {
    const std::vector<TextFind::Match>& matches = m_find.Matches();
    for (const Row& row : layout.rows) { // and not all from the first to the last one: a closed block can have many
        const Position start{row.line, row.start};
        auto match = std::ranges::lower_bound(matches, start, {}, &TextFind::Match::at);
        if (row.start > 0 && match != matches.begin() && std::prev(match)->End() > start) --match; // it began in the row above
        for (; match != matches.end() && match->at.line == row.line && (row.isLast || match->at.column < row.end); ++match) DrawSelected(layout, row, match->at, match->End(), kMatch);
    }
}

/// The bracket at each cursor and its pair, looked for only when the text or a cursor is another one.
void CodeView::DrawBrackets(const Layout& layout, const std::vector<Caret>& carets) {
    std::pair<int, std::vector<Position>> now{m_buffer.Revision(), {}};
    for (const Caret& caret : carets) now.second.push_back(caret.cursor);
    if (now != m_bracketsOf) {
        m_brackets.clear();
        for (const Position place : now.second)
            if (const auto pair = m_buffer.BracketsAt(place, kLettersForPairs / static_cast<int>(now.second.size()))) m_brackets.insert(m_brackets.end(), {pair->from, pair->to});
        m_bracketsOf = std::move(now);
    }
    for (const Position at : m_brackets) DrawSelection(layout, at, {at.line, at.column + 1}, kBracket);
}

/// One line for each step of the indent. The one of the block of the cursor is lighter.
void CodeView::DrawGuides(const Layout& layout) {
    if (!GetSettings().On("code.indent-guides")) return;
    const std::vector<std::string>& lines = m_buffer.Lines();
    const int indent = IndentSize();
    if (const std::array now{m_buffer.cursor.line, m_buffer.Revision(), indent}; std::exchange(m_guideOf, now) != now) m_guide = GuideAround(lines, m_buffer.cursor.line, indent);
    const float width = std::max(1.0f, ImFloor(Px(1)));
    for (const Row& row : layout.rows) {
        const int line = row.line;
        const float top = layout.Top(row.number);
        const int most = row.start > 0 ? (row.hang + indent - 1) / indent : layout.lastColumn / indent + 1, steps = std::min(GuidesOf(lines, line, indent), most);
        for (int step = layout.firstColumn / indent; step < steps; ++step) {
            const float x = ImFloor(layout.origin.x + static_cast<float>(step * indent) * layout.cell.x);
            const bool isOfCursor = step == m_guide.step && line >= m_guide.first && line <= m_guide.last;
            ImGui::GetWindowDrawList()->AddRectFilled({x, top}, {x + width, top + layout.cell.y}, isOfCursor ? kCursorGuide : kGuide);
        }
    }
}

/// Only the letters between the two sides of the window: a line can have millions of them.
void CodeView::DrawRow(const Layout& layout, const Row& row, float top) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const std::string& text = m_buffer.Lines()[Index(row.line)];
    const std::vector<Token>& tokens = TokensOf(row.line);
    const float y = top + (layout.cell.y - ImGui::GetFontSize()) * 0.5f;
    int column = row.hang;
    for (auto token = std::ranges::upper_bound(tokens, row.start, {}, EndOfToken); token != tokens.end() && token->start < row.end; ++token) {
        size_t at = Index(std::max(token->start, row.start));
        const size_t end = Index(std::min(EndOfToken(*token), row.end));
        column += Skip(text, at, end, layout.firstColumn - column);
        const size_t start = at;
        const float x = layout.origin.x + static_cast<float>(column) * layout.cell.x;
        column += Skip(text, at, end, layout.lastColumn - column);
        if (at > start) draw->AddText({x, y}, ColorOf(token->kind), text.data() + start, text.data() + at);
        if (column >= layout.lastColumn) return;
    }
}

const std::vector<int>& CodeView::TabsOf(int line) {
    const auto [slot, isNew] = m_tabStarts.try_emplace(line);
    if (isNew && m_tabs) slot->second = m_tabs->StartsIn(m_buffer.Lines()[Index(line)]);
    return slot->second;
}

void CodeView::DrawSpaces(const Layout& layout, const std::vector<Caret>& carets) {
    const int wanted = GetSettings().Choice("code.whitespace");
    if (wanted == kNoSpaces) return;
    if (wanted != kSelectedSpaces) return DrawSpaces(layout, {}, {static_cast<int>(m_buffer.Lines().size()), 0});
    for (const Caret& caret : carets)
        if (caret.HasSelection()) DrawSpaces(layout, caret.Start(), caret.End());
}

void CodeView::DrawSpaces(const Layout& layout, Position from, Position to) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float dot = std::max(1.0f, std::round(ImGui::GetFontSize() * 0.12f)), head = std::round(layout.cell.x * 0.3f);
    const int size = m_tabs ? m_tabs->Size() : 0;
    for (auto row = std::ranges::lower_bound(layout.rows, from.line, {}, &Row::line); row != layout.rows.end() && row->line <= to.line; ++row) {
        const int line = row->line, start = line == from.line ? from.column : 0;
        const std::string& text = m_buffer.Lines()[Index(line)];
        const size_t end = Index(line == to.line ? std::min(to.column, row->end) : row->end);
        const std::vector<int>& tabs = TabsOf(line);
        const float middle = ImFloor(layout.Top(row->number) + layout.cell.y / 2);
        size_t at = Index(row->start);
        int column = row->hang + Skip(text, at, end, layout.firstColumn);
        auto tab = tabs.begin();
        while (at < end && column < layout.lastColumn) {
            const int place = static_cast<int>(at);
            const float x = layout.origin.x + static_cast<float>(column) * layout.cell.x;
            while (tab != tabs.end() && *tab + size <= place) ++tab;
            if (tab != tabs.end() && *tab <= place) {
                const int rest = *tab + size - place;
                const float left = x - static_cast<float>(place - *tab) * layout.cell.x + head, right = x + static_cast<float>(rest) * layout.cell.x - head;
                if (place + rest > start) {
                    draw->AddLine({left, middle}, {right, middle}, kSpace, dot / 2);
                    draw->AddLine({right - head, middle - head}, {right, middle}, kSpace, dot / 2);
                    draw->AddLine({right - head, middle + head}, {right, middle}, kSpace, dot / 2);
                }
                at += Index(rest), column += rest;
                continue;
            }
            column += Skip(text, at, end, 1);
            const float corner = ImFloor(x + (layout.cell.x - dot) / 2);
            if (text[Index(place)] == ' ' && place >= start) draw->AddRectFilled({corner, middle - ImFloor(dot / 2)}, {corner + dot, middle - ImFloor(dot / 2) + dot}, kSpace);
        }
    }
}

float CodeView::EndOf(const Layout& layout, const Row& row) const { return layout.origin.x + static_cast<float>(ColumnsTo(row, row.end)) * layout.cell.x; }

static ImU32 ColorOf(ProblemLevel level) { return level == ProblemLevel::Error ? color::kRed : level == ProblemLevel::Warning ? color::kGold : color::kBlue; }

/// Underlines the letters, or the whole line when the problem has none, and writes the message after the line. The mouse over the
/// letters shows all of it.
void CodeView::DrawProblem(const Layout& layout, const CodeProblem& problem, bool hasMessage) const {
    const int line = std::clamp(problem.line - 1, 0, static_cast<int>(m_buffer.Lines().size()) - 1);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const std::string& text = m_buffer.Lines()[Index(line)];
    for (auto row = std::ranges::lower_bound(layout.rows, line, {}, &Row::line); row != layout.rows.end() && row->line == line; ++row) {
        const float x = layout.origin.x, top = layout.Top(row->number);
        const float start = x + static_cast<float>(row->start > 0 ? Index(row->hang) : std::min(text.find_first_not_of(' '), text.size())) * layout.cell.x;
        const float end = std::max(EndOf(layout, *row), start + layout.cell.x * 2);
        float from = start, to = end;
        if (problem.level != ProblemLevel::Error || problem.from != problem.to || problem.from.column > 0) { // a server says the letters
            const int last = problem.to.line > line ? static_cast<int>(text.size()) : problem.to.column;
            const auto place = [&](int column) { return x + static_cast<float>(ColumnsTo(*row, std::clamp(column, row->start, row->end))) * layout.cell.x; };
            from = place(problem.from.column), to = std::max(place(last), from + layout.cell.x);
            if (problem.from.column > row->end || (last <= row->start && row->start > 0)) to = from; // in another row of the line
        }
        const ImU32 tint = ColorOf(problem.level);
        if (to > from && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect({from, top}, {to, top + layout.cell.y})) {
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(8), Px(6))); // the one of the text is 0
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(Px(520));
            ImGui::TextUnformatted(problem.text.c_str());
            NameItem(problem.text);
            ImGui::TextDisabled("%s", problem.source.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
            ImGui::PopStyleVar();
        }
        const float step = Px(3), bottom = top + layout.cell.y - Px(2), waveEnd = std::min(to, x + static_cast<float>(layout.lastColumn) * layout.cell.x);
        for (float at = from, rise = -Px(2), y = bottom; at < waveEnd; at += step, y += rise, rise = -rise) {
            const float width = std::min(step, waveEnd - at); // the last one ends with the letters
            draw->AddLine({at, y}, {at + width, y + rise * width / step}, tint, Px(1));
        }
        if (!row->isLast || !hasMessage) continue;
        const float inset = (layout.cell.y - ImGui::GetFontSize()) * 0.5f;
        const next::Fold* fold = m_folds.At(line);
        const float room = fold && fold->isClosed ? CountWidth(*fold) + layout.cell.x : 0;
        const char* const text = problem.text.c_str();
        draw->AddText({end + layout.cell.x * 3 + room, top + inset}, problem.level == ProblemLevel::Error ? IM_COL32(200, 120, 115, 255) : IM_COL32(178, 148, 96, 255), text, text + std::min(problem.text.find('\n'), problem.text.size()));
    }
}

void CodeView::DrawCursor(const Layout& layout, const Caret& caret) const {
    const Row row = RowAt(RowOf(caret));
    const float x = layout.origin.x + static_cast<float>(ColumnsTo(row, caret.cursor.column)) * layout.cell.x, top = layout.Top(row.number);
    ImGui::GetWindowDrawList()->AddRectFilled({x, top + Px(2)}, {x + Px(2), top + layout.cell.y - Px(2)}, kCurrentNumber);
}

void CodeView::DrawText(const Layout& layout, const std::vector<CodeProblem>& problems, const CodeDiffMarks* diff) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 window = ImGui::GetWindowPos();
    std::vector<Caret> carets = m_buffer.Carets();
    const bool hasSelection = std::ranges::any_of(carets, &Caret::HasSelection);
    std::erase_if(carets, [&](const Caret& caret) { return caret.End().line < layout.rows.front().line || caret.Start().line > layout.rows.back().line; });
    for (const Caret& caret : carets)
        if (const float top = layout.Top(m_folds.RowOf(caret.cursor.line)); !hasSelection)
            draw->AddRectFilled({window.x, top}, {window.x + ImGui::GetWindowWidth(), top + static_cast<float>(m_folds.RowsOf(caret.cursor.line)) * layout.cell.y}, kCurrentLine);
    if (m_buffer.part) DrawSelection(layout, m_buffer.part->from, m_buffer.part->to, kPart);
    DrawMatches(layout);
    for (const Caret& caret : carets)
        if (caret.HasSelection()) DrawSelection(layout, caret.Start(), caret.End(), kSelected);
    DrawBrackets(layout, carets);
    DrawGuides(layout);
    for (const Row& row : layout.rows) DrawRow(layout, row, layout.Top(row.number));
    DrawSpaces(layout, carets);
    for (int told = 0; const CodeProblem& problem : problems) { // sorted by line, and each line has room for one message
        const bool isTold = problem.level <= ProblemLevel::Warning && problem.line != told;
        if (isTold) told = problem.line;
        DrawProblem(layout, problem, isTold);
    }
    if (const bool isBlinkOn = std::fmod(ImGui::GetTime() - m_blinkStart, 1.0) < 0.55; ImGui::IsWindowFocused() && isBlinkOn)
        for (const Caret& caret : carets) DrawCursor(layout, caret);

    // The numbers stay in place when the text scrolls to the side.
    draw->AddRectFilled({window.x, window.y}, {window.x + layout.gutter - Px(kGutterEnd), window.y + ImGui::GetWindowHeight()}, color::kBackground);
    for (const Row& row : layout.rows) {
        if (row.start > 0) continue;
        const auto worst = std::ranges::min_element(problems, {}, [&](const CodeProblem& each) { return each.line == row.line + 1 ? static_cast<int>(each.level) : 9; });
        const bool isWrong = worst != problems.end() && worst->line == row.line + 1 && worst->level <= ProblemLevel::Warning;
        const bool isCurrent = std::ranges::any_of(carets, [&](const Caret& caret) { return caret.cursor.line == row.line; });
        DrawNumber(layout, row.line, layout.Top(row.number), isWrong ? ColorOf(worst->level) : isCurrent ? kCurrentNumber : kLineNumber);
    }
    if (diff) DrawMarks(layout, *diff);
}

/// What changed since the last commit: a bar along the rows of a line, and a triangle where lines are gone.
void CodeView::DrawMarks(const Layout& layout, const CodeDiffMarks& diff) const {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float x = ImGui::GetWindowPos().x + layout.gutter - Px(kMarkStart);
    for (const Row& row : layout.rows) {
        const LineChange mark = Index(row.line) < diff.lines.size() ? diff.lines[Index(row.line)] : LineChange::None;
        const float top = layout.Top(row.number);
        if (mark != LineChange::None) draw->AddRectFilled({x, top}, {x + Px(3), top + layout.cell.y}, mark == LineChange::Added ? color::kGreen : color::kBlue);
    }
    for (const int after : diff.deletedAfter) {
        if (after < layout.rows.front().line - 1 || after > layout.rows.back().line || m_folds.Hides(after)) continue;
        const float y = layout.Top(after < 0 ? 0 : m_folds.RowOf(after) + m_folds.RowsOf(after));
        draw->AddTriangleFilled({x, y - Px(3)}, {x + Px(5), y}, {x, y + Px(3)}, color::kRed);
    }
}

void CodeView::DrawNumber(const Layout& layout, int line, float top, ImU32 tint) {
    const std::string number = std::to_string(line + 1);
    const float x = ImGui::GetWindowPos().x + layout.gutter - Px(kNumberEnd) - static_cast<float>(number.size()) * layout.cell.x;
    ImGui::GetWindowDrawList()->AddText({x, top + (layout.cell.y - ImGui::GetFontSize()) * 0.5f}, tint, number.c_str());
}

float CodeView::DrawLeads(const Layout& layout) {
    const std::vector<Folds::Lead> leads = m_folds.Leads(m_scrollY / layout.cell.y, MostLeads());
    if (leads.empty()) return 0;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 window = ImGui::GetWindowPos(), start = ImGui::GetCursorScreenPos();
    const float right = window.x + ImGui::GetWindowWidth(), bottom = window.y + (leads.back().row + 1) * layout.cell.y;
    for (size_t i = 0; i < leads.size(); ++i) {
        const int line = HeadOf(leads[i].line);
        const std::string& text = m_buffer.Lines()[Index(line)];
        const float top = window.y + leads[i].row * layout.cell.y, begin = window.y + static_cast<float>(i) * layout.cell.y; // the ones before it are over what is pushed out
        ImGui::PushID(line);
        ImGui::SetCursorScreenPos({window.x, begin});
        if (ImGui::InvisibleButton("##lead", {right - window.x, std::max(1.0f, top + layout.cell.y - begin)})) {
            m_buffer.MoveTo({line, static_cast<int>(std::min(text.find_first_not_of(' '), text.size()))}, false);
            m_followCursor = true;
        }
        NameItem(text.substr(std::min(text.find_first_not_of(' '), text.size())));
        ImGui::PopID();
        const bool isOver = ImGui::IsItemHovered();
        if (isOver) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        m_isOverButton |= isOver;
        ImGui::PushClipRect({window.x, begin}, {right, bottom}, true);
        draw->AddRectFilled({window.x, top}, {right, top + layout.cell.y}, isOver ? kCurrentLine : color::kBackground);
        DrawNumber(layout, line, top, isOver ? kCurrentNumber : kLineNumber);
        ImGui::PushClipRect({window.x + layout.gutter - Px(kGutterEnd), begin}, {right, bottom}, true);
        DrawRow(layout, PartAt(line, 0), top);
        ImGui::PopClipRect();
        ImGui::PopClipRect();
    }
    draw->AddRectFilled({window.x, bottom}, {right, bottom + std::max(1.0f, ImFloor(Px(1)))}, kGuide);
    ImGui::SetCursorScreenPos(start);
    return bottom - window.y;
}

std::string CodeView::CountOf(const next::Fold& fold) {
    const int hidden = fold.last - fold.first;
    return std::format("{} line{}", hidden, hidden == 1 ? "" : "s");
}

float CodeView::CountWidth(const next::Fold& fold) { return ImGui::CalcTextSize(CountOf(fold).c_str()).x + Px(8); }

void CodeView::DrawFolds(const Layout& layout) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 window = ImGui::GetWindowPos(), start = ImGui::GetCursorScreenPos(), mouse = ImGui::GetMousePos();
    const float left = window.x + layout.gutter - Px(kArrowStart), side = Px(kArrowStart - kGutterEnd);
    const bool isOverNumbers = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && mouse.x < left + side;
    int pressed = -1;
    for (const Row& row : layout.rows) {
        const int line = row.line;
        const next::Fold* fold = m_folds.At(line);
        if (!fold || (!fold->isClosed && !isOverNumbers)) continue;
        const float top = layout.Top(row.number);
        ImGui::PushID(line);
        if (row.start == 0) {
            ImGui::SetCursorScreenPos({left, top});
            if (ImGui::InvisibleButton("##fold", {side, layout.cell.y})) pressed = line;
            NameItem(fold->isClosed ? "Unfold" : "Fold");
            m_isOverButton |= ImGui::IsItemHovered();
            const ImU32 tint = ImGui::IsItemHovered() ? color::kText : color::kMuted;
            PushText(GetFonts().body, GetSettings().Number("code.text-size") / ImGui::GetStyle().FontScaleMain);
            const char* arrow = fold->isClosed ? icon::kChevronRight : icon::kChevronDown;
            const ImVec2 size = ImGui::CalcTextSize(arrow);
            draw->AddText({ImFloor(left + (side - size.x) / 2), ImFloor(top + (layout.cell.y - size.y) / 2)}, tint, arrow);
            ImGui::PopFont();
        }
        const ImVec2 room(CountWidth(*fold), layout.cell.y - Px(4));
        float x = EndOf(layout, row) + layout.cell.x;
        if (m_folds.IsWrapped()) x = std::min(x, window.x + ImGui::GetWindowWidth() - ImGui::GetStyle().ScrollbarSize - room.x - Px(2)); // over the last letters of a full row: nobody can scroll to it
        if (fold->isClosed && row.isLast && x > left + side) {
            const std::string count = CountOf(*fold);
            ImGui::SetCursorScreenPos({x, top + Px(2)});
            if (ImGui::InvisibleButton("##count", room)) pressed = line;
            NameItem(count);
            m_isOverButton |= ImGui::IsItemHovered();
            if (m_folds.IsWrapped()) draw->AddRectFilled({x, top + Px(2)}, {x + room.x, top + Px(2) + room.y}, color::kBackground, Px(metric::kSmallCorner));
            draw->AddRectFilled({x, top + Px(2)}, {x + room.x, top + Px(2) + room.y}, kPart, Px(metric::kSmallCorner));
            draw->AddText({x + Px(4), top + (layout.cell.y - ImGui::GetFontSize()) * 0.5f}, ImGui::IsItemHovered() ? color::kText : color::kMuted, count.c_str());
        }
        ImGui::PopID();
    }
    ImGui::SetCursorScreenPos(start);
    if (pressed >= 0) SetFold(pressed, !m_folds.At(pressed)->isClosed);
}

/// The file in small. One that does not fit moves with the scroll, as in VS Code.
void CodeView::DrawMinimap(ImVec2 from, ImVec2 size, const std::vector<CodeProblem>& problems) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float step = Px(kMinimapLine), letter = Px(kMinimapLetter), lineHeight = LineHeight();
    const int count = m_folds.Rows(), fits = std::max(1, static_cast<int>(size.y / step)); // rows, as all that is counted here
    const int first = count > fits && m_scrollMax > 0 ? static_cast<int>(std::min(m_scrollY / m_scrollMax, 1.0f) * static_cast<float>(count - fits)) : 0, last = std::min(count, first + fits + 1);
    const auto top = [&](float row) { return from.y + (row - static_cast<float>(first)) * step; };
    draw->AddRectFilled(from, {from.x + size.x, from.y + size.y}, color::kBackground);
    ImGui::PushClipRect(from, {from.x + size.x, from.y + size.y}, true);
    ReadUpTo(m_folds.LineAt(last - 1));
    const size_t columns = static_cast<size_t>(size.x / letter);
    for (int number = first; number < last; ++number) {
        const Row row = RowAt(number);
        const std::vector<Token>& tokens = TokensOf(row.line);
        const size_t begin = Index(row.start), most = std::min(begin + columns, Index(row.end));
        const std::string_view text = std::string_view(m_buffer.Lines()[Index(row.line)]).substr(0, most); // a search for a space goes no further
        for (auto token = std::ranges::upper_bound(tokens, row.start, {}, EndOfToken); token != tokens.end() && Index(token->start) < most; ++token) {
            const size_t end = std::min(Index(EndOfToken(*token)), most);
            for (size_t start = std::max(Index(token->start), begin); start < end;) {
                const size_t word = std::min(text.find_first_not_of(' ', start), end), stop = std::min(text.find(' ', word), end);
                const ImVec2 at(from.x + Px(6) + static_cast<float>(word - begin + Index(row.hang)) * letter, top(static_cast<float>(number)));
                if (stop > word) draw->AddRectFilled(at, {at.x + static_cast<float>(stop - word) * letter, at.y + step * 0.6f}, (ColorOf(token->kind) & 0x00FFFFFF) | 0x90000000);
                start = stop;
            }
        }
    }
    for (const CodeProblem& problem : problems) {
        if (problem.level > ProblemLevel::Warning) continue;
        const float y = top(static_cast<float>(m_folds.RowOf(problem.line - 1)));
        draw->AddRectFilled({from.x, y}, {from.x + size.x, y + step * static_cast<float>(m_folds.RowsOf(problem.line - 1))}, (ColorOf(problem.level) & 0x00FFFFFF) | 0x78000000);
    }
    const float height = m_viewHeight / lineHeight * step, slider = top(m_scrollY / lineHeight), travel = std::min(size.y, static_cast<float>(count) * step) - height;
    ImGui::SetCursorScreenPos(from);
    ImGui::InvisibleButton("##minimap", size);
    const float mouse = ImGui::GetMousePos().y;
    if (ImGui::IsItemActivated()) {
        m_sliderStart = m_scrollY;
        if (mouse < slider || mouse > slider + height) m_sliderStart = std::clamp((static_cast<float>(first) + (mouse - from.y) / step) * lineHeight - m_viewHeight / 2, 0.0f, m_scrollMax), m_wantedLine = LineOf(m_sliderStart);
    } else if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) && travel > 0) {
        m_wantedLine = LineOf(std::clamp(m_sliderStart + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).y / travel * m_scrollMax, 0.0f, m_scrollMax));
    }
    draw->AddRectFilled({from.x, slider}, {from.x + size.x, slider + height}, IM_COL32(255, 255, 255, ImGui::IsItemHovered() || ImGui::IsItemActive() ? 34 : 20));
    ImGui::PopClipRect();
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

bool CodeView::IsOnScreen(const Caret& caret) const {
    const float top = static_cast<float>(RowOf(caret)) * LineHeight() - ImGui::GetScrollY();
    return top >= LeadRoom(ImGui::GetScrollY()) && top + LineHeight() <= m_viewHeight;
}

/// Follows the cursor, or goes where Go to line, Find or the minimap asked. Of several it follows the one that was added now, and
/// else the first one when the screen has none.
void CodeView::Scroll(const Layout& layout) {
    const std::vector<Caret> carets = m_buffer.Carets();
    const bool isAdded = m_buffer.Others().size() > m_lastOthers;
    if (carets.size() > 1 && !isAdded && std::ranges::any_of(carets, [&](const Caret& caret) { return IsOnScreen(caret); })) m_followCursor = false;
    const Caret& followed = isAdded ? carets.back() : carets.front();
    const Row row = RowAt(RowOf(followed));
    const float line = static_cast<float>(row.number) * layout.cell.y, cursorX = static_cast<float>(ColumnsTo(row, followed.cursor.column)) * layout.cell.x;
    if (m_centersCursor) ImGui::SetScrollY(std::max(0.0f, line - m_viewHeight / 2));
    else if (m_wantedLine >= 0) ImGui::SetScrollY(ScrollOf(m_wantedLine));
    else if (m_followCursor && line < ImGui::GetScrollY() + LeadRoom(ImGui::GetScrollY())) {
        float scroll = line; // and as much higher as the lines that stay at the top there need
        while (scroll > 0 && LeadRoom(scroll) > line - scroll) scroll -= layout.cell.y;
        ImGui::SetScrollY(std::max(0.0f, scroll));
    }
    else if (m_followCursor && line + layout.cell.y * 2 > ImGui::GetScrollY() + m_viewHeight) ImGui::SetScrollY(line + layout.cell.y * 2 - m_viewHeight);
    if ((m_followCursor || m_centersCursor) && !m_folds.IsWrapped()) {
        const float room = ImGui::GetWindowWidth() - layout.gutter - layout.cell.x * 4;
        if (cursorX < ImGui::GetScrollX()) ImGui::SetScrollX(cursorX);
        if (cursorX > ImGui::GetScrollX() + room) ImGui::SetScrollX(cursorX - room);
    }
    m_centersCursor = false;
    m_wantedLine = -1;
    m_followCursor = false;
}

float CodeView::LineHeight() { return ImFloor(Px(GetSettings().Number("code.text-size") * GetSettings().Number("code.line-height") / 100)); }

bool CodeView::Draw(const std::vector<CodeProblem>& problems, const char* run, const CodeDiffMarks* diff) {
    Refresh();
    const ImVec2 area = ImGui::GetContentRegionAvail(), corner = ImGui::GetCursorScreenPos();
    if (area.x < 1 || area.y < 1) return false;
    const float minimap = area.x > Px(500) && GetSettings().On("code.minimap") ? Px(kMinimapWidth) : 0;
    if (std::exchange(m_wantsFocus, false) || ImGui::IsWindowFocused()) ImGui::SetNextWindowFocus(); // a click beside the text leaves the keys to it
    const float above = std::min(m_findRoom, area.y / 2), moved = above - std::exchange(m_textStart, above);
    if (moved != 0 && m_scrollY > 0) ImGui::SetNextWindowScroll({-1, std::max(0.0f, m_scrollY + moved)}); // the lines stay where they are, but at the start of a file they make room
    if (above > 0) ImGui::GetWindowDrawList()->AddRectFilled(corner, {corner.x + area.x - minimap, corner.y + above}, color::kBackground), ImGui::SetCursorScreenPos({corner.x, corner.y + above});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kBackground);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    Wrap(area.x - minimap);
    ImGui::BeginChild("##code", {area.x - minimap, area.y - above}, 0,
                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | (m_folds.IsWrapped() ? 0 : ImGuiWindowFlags_HorizontalScrollbar) | ImGuiWindowFlags_AlwaysVerticalScrollbar);
    PushFace();
    const ImVec2 start = ImGui::GetCursorScreenPos(), window = ImGui::GetWindowPos();
    m_viewHeight = ImGui::GetWindowHeight();
    m_scrollY = ImGui::GetScrollY();
    m_scrollMax = ImGui::GetScrollMaxY();
    Layout layout = Measured();
    layout.firstRow = std::clamp(static_cast<int>(m_scrollY / layout.cell.y), 0, m_folds.Rows() - 1);
    // From the window and not from the start of the text, which is millions of pixels away in a long file.
    layout.origin = {start.x + layout.gutter, window.y + static_cast<float>(layout.firstRow) * layout.cell.y - m_scrollY};
    layout.firstColumn = static_cast<int>(ImGui::GetScrollX() / layout.cell.x);
    layout.lastColumn = layout.firstColumn + static_cast<int>(area.x / layout.cell.x) + 2;
    const int page = std::max(1, static_cast<int>(m_viewHeight / layout.cell.y) - 1);

    const Position before = m_buffer.cursor;
    HandleInput(page);
    HandleMouse(layout);
    if (m_buffer.cursor != before) m_wantsFirst = false; // the person went on in the text while the search was going on
    Refresh();
    for (const Caret& caret : m_buffer.Carets()) { // whoever took them there: a key, Find, Go to Line, an undo
        if (m_folds.HiddenLines() == 0) break;
        if (m_areFoldsOld && m_folds.Hides(caret.cursor.line)) FindFoldsNow(); // a line that was put before a closed one leaves it closed, in a long text too
        m_folds.Show(caret.cursor.line);
    }

    const int rows = m_folds.Rows(); // the keys may have changed it
    layout.firstRow = std::min(layout.firstRow, rows - 1);
    for (int row = layout.firstRow; row <= std::min(rows - 1, layout.firstRow + page + 2); ++row) layout.rows.push_back(RowAt(row));
    const Row cursor = RowAt(CursorRow());
    const float cursorX = static_cast<float>(ColumnsTo(cursor, m_buffer.cursor.column)) * layout.cell.x;
    Scroll(layout);
    m_lastCursor = m_buffer.cursor;
    m_lastNewest = m_buffer.Newest().cursor;
    m_lastOthers = m_buffer.Others().size();
    m_topLine = LineOf(ImGui::GetScrollY());
    ReadUpTo(layout.rows.back().line);
    DrawText(layout, problems, diff);
    DrawHover(layout);
    m_isOverButton = false;
    const float leads = DrawLeads(layout);
    ImGui::PushClipRect({window.x, window.y + leads}, {window.x + ImGui::GetWindowWidth(), window.y + m_viewHeight}, true); // no arrow of a line that is under them
    DrawFolds(layout);
    ImGui::PopClipRect();
    ImGui::Dummy({m_folds.IsWrapped() ? 1 : layout.gutter + static_cast<float>(m_longest + 8) * layout.cell.x, static_cast<float>(rows + kRowsAfter) * layout.cell.y});
    const ImVec2 below(layout.origin.x + cursorX, layout.Top(cursor.number) + layout.cell.y + Px(2));
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (minimap > 0) DrawMinimap({corner.x + area.x - minimap, corner.y}, {minimap, area.y}, problems);

    ImVec2 free(corner.x + area.x - minimap - ImGui::GetStyle().ScrollbarSize - Px(metric::kGap), corner.y + Px(metric::kGap));
    const float side = Px(metric::kAction);
    const ImVec2 button(free.x - side, free.y);
    if (run) free.x = button.x - Px(metric::kGap);
    DrawFind(free, free.x - corner.x); // right after the text: ImGui puts the back of a child under the text when another one that it does not touch is between them
    bool runs = false;
    if (run) {
        ImGui::SetCursorScreenPos(button);
        ImGui::BeginChild("##run", {side, side}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
        runs = IconButton("run", icon::kPlay, run);
        ImGui::EndChild();
    }
    DrawSuggestions(below);
    DrawSignature(below);
    return runs;
}

} // namespace next
