#include "code/code_view.h"
#include "code/code_view_parts.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr float kMinimapLine = 3;
constexpr float kMinimapLetter = 0.9f;
/// Letters that are read for the pairs of the brackets at the cursors, about 4 ms. A bracket without its pair would read all the text.
constexpr int kLettersForPairs = 4000000;
constexpr float kNumberEnd = 32;
constexpr float kMarkStart = 26;
constexpr float kArrowStart = 21;
/// The options of code.whitespace, in their order.
enum SpacesShown { kNoSpaces, kSelectedSpaces };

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

int EndOfToken(const Token& token) { return token.start + token.length; }

} // namespace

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

} // namespace next
