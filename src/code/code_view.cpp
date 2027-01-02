#include "code/code_view.h"
#include "code/code_view_parts.h"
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
constexpr float kFindWidth = 524;
constexpr float kFindCount = 90;
constexpr int kFindMoved = 5; // buttons that go under the field in a narrow box: the options and the steps
constexpr size_t kMostTokens = 4000;
/// Up to here a frame finds what can be closed. A longer text is read in another thread, after a rest.
constexpr size_t kFoldsInFrame = 500;
constexpr int kMostLeads = 5;
/// Room under the last row, to see that the text ends there.
constexpr int kRowsAfter = 4;
constexpr double kFoldRest = 0.3; // seconds
/// When wrapping all lines takes longer than this, it waits until the width has rested for so many seconds.
constexpr std::chrono::milliseconds kQuickWrap{4};
constexpr double kWidthRest = 0.15;
/// From the text to the left: the arrow of a block, the mark of git and the number.
constexpr float kNumberRoom = 48;
/// What a frame gives to read lines that are not read yet.
constexpr std::chrono::milliseconds kReadTime{4};

constexpr ImU32 kWidget = IM_COL32(32, 33, 34, 255);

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
