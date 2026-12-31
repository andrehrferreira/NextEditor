#include "code/text_buffer.h"
#include "platform/files.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <ranges>
#include <unordered_map>

namespace next {

int IndentSize() { return static_cast<int>(GetSettings().Number("code.indent")); }

namespace {

std::string OneIndent() { return std::string(static_cast<size_t>(IndentSize()), ' '); }

bool IsContinuation(char letter) { return (static_cast<unsigned char>(letter) & 0xC0) == 0x80; }
bool IsWord(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_' || static_cast<unsigned char>(letter) >= 0x80; }
int Size(const std::string& line) { return static_cast<int>(line.size()); }
size_t Index(int value) { return static_cast<size_t>(value); }

std::vector<std::string> SplitLines(std::string_view text, int tab = IndentSize()) {
    std::vector<std::string> lines(1);
    for (const char letter : text) {
        if (letter == '\n') lines.emplace_back();
        else if (letter == '\t') lines.back().append(static_cast<size_t>(tab), ' ');
        else if (letter != '\r') lines.back() += letter;
    }
    return lines;
}

std::string TextOf(const std::vector<std::string>& lines) {
    std::string text;
    for (size_t i = 0; i < lines.size(); ++i) text += (i ? "\n" : "") + lines[i];
    return text;
}

/// Words and brackets after which the next line goes one step in.
bool OpensBlock(std::string_view line) {
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
    for (const std::string_view ending : {"{", "(", "[", ":", " then", " do", "else"})
        if (line.ends_with(ending)) return true;
    return false;
}

} // namespace

std::string AsShown(std::string_view text, int tab) { return TextOf(SplitLines(text, tab)); }

std::string WithTabsOf(const std::string& text, const std::string& original, int tab) {
    if (!original.contains('\t')) return text;
    const TabbedLines tabbed(original, tab);
    std::vector<std::string> lines = SplitLines(text);
    for (std::string& line : lines) line = tabbed.InFile(line);
    return TextOf(lines);
}

TabbedLines::TabbedLines(std::string_view original, int tab) : m_tab(tab) {
    for (const auto part : std::views::split(original, '\n')) {
        std::string line(part.begin(), part.end());
        std::erase(line, '\r');
        m_indentsWithTabs |= line.starts_with('\t');
        m_known.emplace(SplitLines(line, tab).front(), line);
    }
}

std::string TabbedLines::InFile(const std::string& line) const {
    if (const auto same = m_known.find(line); same != m_known.end()) return same->second;
    const size_t spaces = std::min(line.find_first_not_of(' '), line.size()), tabs = m_indentsWithTabs ? spaces / Index(m_tab) : 0;
    return std::string(tabs, '\t') + line.substr(tabs * Index(m_tab));
}

std::vector<int> TabbedLines::StartsIn(const std::string& line) const {
    std::vector<int> starts;
    int column = 0;
    for (const char letter : InFile(line)) {
        if (letter == '\t') starts.push_back(column);
        column += letter == '\t' ? m_tab : 1;
    }
    return starts;
}

void TextBuffer::Load(std::string_view text) { m_lines = SplitLines(text); }

std::string TextBuffer::TextBetween(Position from, Position to) const {
    if (from.line == to.line) return m_lines[Index(from.line)].substr(Index(from.column), Index(to.column - from.column));
    std::string text = m_lines[Index(from.line)].substr(Index(from.column));
    for (int line = from.line + 1; line < to.line; ++line) text += "\n" + m_lines[Index(line)];
    return text + "\n" + m_lines[Index(to.line)].substr(0, Index(to.column));
}

std::string TextBuffer::WordBeforeCursor() const {
    const std::string& line = m_lines[Index(cursor.line)];
    int start = cursor.column;
    while (start > 0 && (IsWord(line[Index(start - 1)]) || line[Index(start - 1)] == '.')) --start;
    return line.substr(Index(start), Index(cursor.column - start));
}

// ─── Cursor ─────────────────────────────────────────────────────────────────

Position TextBuffer::Clamp(Position position) const {
    position.line = std::clamp(position.line, 0, static_cast<int>(m_lines.size()) - 1);
    const std::string& line = m_lines[Index(position.line)];
    position.column = std::clamp(position.column, 0, Size(line));
    while (position.column > 0 && position.column < Size(line) && IsContinuation(line[Index(position.column)])) --position.column;
    return position;
}

Position TextBuffer::Beside(Position position, int direction) const {
    const std::string& line = m_lines[Index(position.line)];
    if (direction < 0 && position.column == 0) return position.line ? Position{position.line - 1, Size(m_lines[Index(position.line - 1)])} : position;
    if (direction > 0 && position.column == Size(line)) return position.line + 1 < static_cast<int>(m_lines.size()) ? Position{position.line + 1, 0} : position;
    do position.column += direction;
    while (position.column > 0 && position.column < Size(line) && IsContinuation(line[Index(position.column)]));
    return position;
}

void TextBuffer::MoveTo(Position position, bool extend) {
    cursor = Clamp(position);
    if (!extend) anchor = cursor;
    std::erase_if(m_pairs, [&](const Part& pair) { return cursor <= pair.from || cursor > pair.to; });
    m_joinTyping = false;
    m_wantedColumn = -1;
}

void TextBuffer::Move(Movement movement, bool extend, int page) {
    const std::string& line = m_lines[Index(cursor.line)];
    Position to = cursor;
    const auto vertical = [&](int lines) {
        const int column = m_wantedColumn >= 0 ? m_wantedColumn : cursor.column;
        MoveTo({cursor.line + lines, column}, extend);
        m_wantedColumn = column;
    };
    switch (movement) {
    case Movement::Up: return vertical(-1);
    case Movement::Down: return vertical(1);
    case Movement::PageUp: return vertical(-page);
    case Movement::PageDown: return vertical(page);
    case Movement::Left: to = HasSelection() && !extend ? SelectionStart() : Beside(cursor, -1); break;
    case Movement::Right: to = HasSelection() && !extend ? SelectionEnd() : Beside(cursor, 1); break;
    case Movement::WordLeft:
        to = Beside(cursor, -1);
        while (to.column > 0 && !IsWord(m_lines[Index(to.line)][Index(to.column)])) --to.column;
        while (to.column > 0 && IsWord(m_lines[Index(to.line)][Index(to.column - 1)])) --to.column;
        break;
    case Movement::WordRight:
        to = Beside(cursor, 1);
        while (to.line == cursor.line && to.column < Size(line) && IsWord(line[Index(to.column)])) ++to.column;
        while (to.line == cursor.line && to.column < Size(line) && !IsWord(line[Index(to.column)])) ++to.column;
        break;
    case Movement::LineStart: {
        const int text = static_cast<int>(std::min(line.find_first_not_of(' '), line.size()));
        to.column = cursor.column == text ? 0 : text;
        break;
    }
    case Movement::LineEnd: to.column = Size(line); break;
    case Movement::Start: to = {}; break;
    case Movement::End: to = EndOfText(); break;
    }
    MoveTo(to, extend);
}

void TextBuffer::SelectAll() {
    anchor = {};
    cursor = EndOfText();
}

void TextBuffer::SelectWordAt(Position position) {
    position = Clamp(position);
    const std::string& line = m_lines[Index(position.line)];
    int from = position.column, to = position.column;
    while (from > 0 && IsWord(line[Index(from - 1)])) --from;
    while (to < Size(line) && IsWord(line[Index(to)])) ++to;
    anchor = {position.line, from};
    cursor = {position.line, to};
}

void TextBuffer::SelectLineAt(int line) {
    anchor = Clamp({line, 0});
    cursor = line + 1 < static_cast<int>(m_lines.size()) ? Position{line + 1, 0} : EndOfText();
}

Position TextBuffer::MatchingBracket() const {
    constexpr std::string_view kOpen = "([{", kClose = ")]}";
    const std::string& line = m_lines[Index(cursor.line)];
    for (const int column : {cursor.column, cursor.column - 1}) {
        if (column < 0 || column >= Size(line)) continue;
        const char letter = line[Index(column)];
        const size_t open = kOpen.find(letter), close = kClose.find(letter);
        if (open == std::string_view::npos && close == std::string_view::npos) continue;
        const int direction = open != std::string_view::npos ? 1 : -1;
        const char other = direction > 0 ? kClose[open] : kOpen[close];
        int depth = 0;
        for (Position at{cursor.line, column}; at.line >= 0 && at.line < static_cast<int>(m_lines.size());) {
            const std::string& current = m_lines[Index(at.line)];
            for (; at.column >= 0 && at.column < Size(current); at.column += direction) {
                depth += current[Index(at.column)] == letter ? 1 : current[Index(at.column)] == other ? -1 : 0;
                if (depth == 0) return at;
            }
            at.line += direction;
            if (at.line >= 0 && at.line < static_cast<int>(m_lines.size())) at.column = direction > 0 ? 0 : Size(m_lines[Index(at.line)]) - 1;
        }
    }
    return cursor;
}

// ─── Changes ────────────────────────────────────────────────────────────────

Position TextBuffer::Splice(Position from, Position to, std::string_view text) {
    m_changed.first = std::min(m_changed.first, from.line);
    m_changed.after = std::min(m_changed.after, static_cast<int>(m_lines.size()) - 1 - to.line);
    std::vector<std::string> added = SplitLines(text);
    const std::string head = m_lines[Index(from.line)].substr(0, Index(from.column));
    const std::string tail = m_lines[Index(to.line)].substr(Index(to.column));
    const Position end{from.line + static_cast<int>(added.size()) - 1, (added.size() == 1 ? from.column : 0) + Size(added.back())};
    added.front() = head + added.front();
    added.back() += tail;
    m_lines.erase(m_lines.begin() + from.line, m_lines.begin() + to.line + 1);
    m_lines.insert(m_lines.begin() + from.line, added.begin(), added.end());
    const auto after = [&](Position place) { return Position{place.line - to.line + end.line, place.line == to.line ? place.column - to.column + end.column : place.column}; };
    std::erase_if(m_pairs, [&](Part& pair) {
        for (Position* sign : {&pair.from, &pair.to})
            if (*sign >= to) *sign = after(*sign);
            else if (*sign >= from) return true; // it is gone
        return pair.from.line != pair.to.line;
    });
    if (!part) return end;
    const auto follow = [&](Position& place, Position inside) {
        if (place < from || (place == from && (from < to || &place == &part->from))) return;
        place = place < to ? inside : after(place);
    };
    follow(part->from, from);
    follow(part->to, end);
    return end;
}

void TextBuffer::Replace(Position from, Position to, std::string_view text, std::string label) {
    from = Clamp(from);
    to = Clamp(to);
    Change change{std::move(label), from, TextBetween(from, to), "", cursor, anchor, m_revision};
    cursor = anchor = Splice(from, to, text);
    change.inserted = TextBetween(from, cursor);
    m_undo.push_back(std::move(change));
    m_redo.clear();
    m_revision = ++m_lastRevision;
    m_joinTyping = false;
    m_wantedColumn = -1;
}

void TextBuffer::Swap(std::vector<Change>& from, std::vector<Change>& to) {
    if (from.empty()) return;
    Change change = std::move(from.back());
    from.pop_back();
    const Position end = [&] {
        const std::vector<std::string> lines = SplitLines(change.inserted);
        return Position{change.from.line + static_cast<int>(lines.size()) - 1, (lines.size() == 1 ? change.from.column : 0) + Size(lines.back())};
    }();
    const Position after = Splice(change.from, end, change.removed);
    std::swap(change.removed, change.inserted);
    std::swap(change.cursorBefore, cursor);
    std::swap(change.anchorBefore, anchor);
    if (&from == &m_redo) cursor = anchor = after;
    std::swap(change.revisionBefore, m_revision);
    to.push_back(std::move(change));
    m_joinTyping = false;
}

void TextBuffer::Type(std::string_view text) {
    const bool joins = m_joinTyping && !HasSelection() && !m_undo.empty() && text != " ";
    if (joins) {
        cursor = anchor = Splice(cursor, cursor, text);
        m_undo.back().inserted += text;
        m_revision = ++m_lastRevision;
    } else {
        Replace(SelectionStart(), SelectionEnd(), text, "Typing");
    }
    m_joinTyping = text.size() < 5 && text.find('\n') == std::string_view::npos;
}

void TextBuffer::TypePair(char open, std::string_view closing) {
    Replace(cursor, cursor, open + std::string(closing), "Typing");
    const int size = static_cast<int>(closing.size());
    cursor.column -= size;
    anchor = cursor;
    // The last of three quotes at the left goes with the first one at the right.
    for (int i = size - 1; i >= 0; --i)
        if (cursor.column > i) m_pairs.push_back({{cursor.line, cursor.column - 1 - i}, {cursor.line, cursor.column + i}});
}

bool TextBuffer::TypeOver(char closing) {
    if (HasSelection() || !std::ranges::contains(m_pairs, cursor, &Part::to) || m_lines[Index(cursor.line)][Index(cursor.column)] != closing) return false;
    MoveTo({cursor.line, cursor.column + 1}, false);
    return true;
}

void TextBuffer::Surround(char open, char closing) {
    Position from = SelectionStart(), to = SelectionEnd();
    const bool isBackwards = cursor < anchor;
    Replace(from, to, open + TextBetween(from, to) + closing, "Surround");
    if (to.line == from.line) ++to.column;
    ++from.column;
    anchor = isBackwards ? to : from;
    cursor = isBackwards ? from : to;
}

void TextBuffer::NewLine() {
    const Position from = SelectionStart(), to = SelectionEnd();
    const std::string before = m_lines[Index(from.line)].substr(0, Index(from.column)), after = m_lines[Index(to.line)].substr(Index(to.column));
    const std::string start = "\n" + before.substr(0, std::min(before.find_first_not_of(' '), before.size()));
    const bool isInPair = !before.empty() && !after.empty() && std::ranges::contains(std::array{"()", "[]", "{}"}, std::string{before.back(), after.front()});
    Replace(from, to, start + (OpensBlock(before) ? OneIndent() : "") + (isInPair ? start : ""), "New line");
    if (isInPair) cursor = anchor = EndOf(cursor.line - 1);
}

void TextBuffer::Erase(bool forward, bool wholeWord) {
    if (!HasSelection()) {
        const Position start = cursor;
        const std::string& line = m_lines[Index(cursor.line)];
        const bool onlySpace = !forward && !wholeWord && cursor.column > 0 && line.find_first_not_of(' ') >= Index(cursor.column);
        const auto pair = forward || wholeWord ? m_pairs.end() : std::ranges::find(m_pairs, cursor, &Part::to);
        if (pair != m_pairs.end() && pair->from.column == cursor.column - 1) return Replace(pair->from, {cursor.line, cursor.column + 1}, "", "Delete");
        if (onlySpace) cursor.column = (cursor.column - 1) / IndentSize() * IndentSize();
        else Move(forward ? (wholeWord ? Movement::WordRight : Movement::Right) : (wholeWord ? Movement::WordLeft : Movement::Left), true);
        anchor = start;
    }
    if (HasSelection()) Replace(SelectionStart(), SelectionEnd(), "", "Delete");
}

std::pair<int, int> TextBuffer::ChosenLines() const {
    const Position from = SelectionStart(), to = SelectionEnd();
    return {from.line, to.column == 0 && to.line > from.line ? to.line - 1 : to.line};
}

void TextBuffer::ReplaceLines(int first, int last, const std::vector<std::string>& lines, std::string label) {
    const bool hadSelection = HasSelection();
    const int fromEnd = Size(m_lines[Index(cursor.line)]) - cursor.column, line = cursor.line - first;
    Replace({first, 0}, EndOf(last), TextOf(lines), std::move(label));
    const int end = first + static_cast<int>(lines.size()) - 1;
    if (hadSelection) {
        anchor = {first, 0};
        cursor = {end, Size(m_lines[Index(end)])};
    } else {
        cursor = anchor = Clamp({std::min(first + line, end), std::max(0, Size(m_lines[Index(std::min(first + line, end))]) - fromEnd)});
    }
}

void TextBuffer::Indent(bool less) {
    const auto [first, last] = ChosenLines();
    std::vector<std::string> lines(m_lines.begin() + first, m_lines.begin() + last + 1);
    for (std::string& line : lines) {
        if (less) line.erase(0, std::min({line.find_first_not_of(' '), OneIndent().size(), line.size()}));
        else if (!line.empty()) line.insert(0, OneIndent());
    }
    ReplaceLines(first, last, lines, less ? "Indent less" : "Indent");
}

void TextBuffer::ToggleComment(std::string_view mark) {
    const auto [first, last] = ChosenLines();
    std::vector<std::string> lines(m_lines.begin() + first, m_lines.begin() + last + 1);
    size_t margin = std::string::npos;
    bool isCommented = true;
    for (const std::string& line : lines) {
        const size_t text = line.find_first_not_of(' ');
        if (text == std::string::npos) continue;
        margin = std::min(margin, text);
        isCommented = isCommented && line.compare(text, mark.size(), mark) == 0;
    }
    if (margin == std::string::npos) return;
    for (std::string& line : lines) {
        const size_t text = line.find_first_not_of(' ');
        if (text == std::string::npos) continue;
        if (isCommented) line.erase(text, mark.size() + (line.size() > text + mark.size() && line[text + mark.size()] == ' ' ? 1 : 0));
        else line.insert(margin, std::string(mark) + " ");
    }
    ReplaceLines(first, last, lines, "Comment");
}

Position TextBuffer::Lower(Position place, int lines) const {
    return place.line + lines < static_cast<int>(m_lines.size()) ? Clamp({place.line + lines, place.column}) : EndOfText();
}

void TextBuffer::CopyLines(int direction) {
    const auto [first, last] = ChosenLines();
    const Position oldCursor = cursor, oldAnchor = anchor, end = EndOf(last);
    Replace(end, end, "\n" + TextBetween({first, 0}, end), "Copy line");
    const int lines = direction > 0 ? last - first + 1 : 0;
    cursor = Lower(oldCursor, lines);
    anchor = Lower(oldAnchor, lines);
}

void TextBuffer::MoveLines(int direction) {
    const auto [first, last] = ChosenLines();
    if (first + direction < 0 || last + direction >= static_cast<int>(m_lines.size())) return;
    const Position oldCursor = cursor, oldAnchor = anchor;
    const int from = std::min(first, first + direction), to = std::max(last, last + direction);
    std::vector<std::string> lines(m_lines.begin() + from, m_lines.begin() + to + 1);
    if (direction < 0) std::rotate(lines.begin(), lines.begin() + 1, lines.end());
    else std::rotate(lines.begin(), lines.end() - 1, lines.end());
    ReplaceLines(from, to, lines, "Move line");
    cursor = Lower(oldCursor, direction);
    anchor = Lower(oldAnchor, direction);
}

void TextBuffer::JoinLines() {
    auto [first, last] = ChosenLines();
    const bool hadSelection = HasSelection();
    if (first == last) ++last;
    if (last == static_cast<int>(m_lines.size())) return;
    std::string joined = m_lines[Index(first)];
    size_t seam = joined.size(); // where the last line begins
    for (int line = first + 1; line <= last; ++line) {
        const std::string_view next = m_lines[Index(line)];
        const size_t text = next.find_first_not_of(' ');
        if (text == std::string_view::npos) continue;
        joined.erase(joined.find_last_not_of(' ') + 1);
        seam = joined.size();
        joined.append(joined.empty() ? "" : " ").append(next.substr(text));
    }
    Replace({first, 0}, EndOf(last), joined, "Join lines");
    cursor = Clamp({first, static_cast<int>(hadSelection ? joined.size() : seam)});
    anchor = hadSelection ? Position{first, 0} : cursor;
}

void TextBuffer::SortLines(bool descending) {
    const auto [first, last] = HasSelection() ? ChosenLines() : std::pair(0, static_cast<int>(m_lines.size()) - (m_lines.back().empty() ? 2 : 1));
    if (last <= first) return;
    std::vector<std::pair<std::string, std::string>> keyed;
    for (int line = first; line <= last; ++line) keyed.emplace_back(SortKey(m_lines[Index(line)]), m_lines[Index(line)]);
    if (descending) std::ranges::stable_sort(keyed, std::greater{});
    else std::ranges::stable_sort(keyed);
    std::vector<std::string> lines;
    for (auto& [key, line] : keyed) lines.push_back(std::move(line));
    if (std::ranges::equal(lines, std::ranges::subrange(m_lines.begin() + first, m_lines.begin() + last + 1))) return;
    ReplaceLines(first, last, lines, "Sort lines");
}

void TextBuffer::ReplaceAll(std::string_view text, std::string label) {
    const Position before = cursor;
    Replace({0, 0}, EndOfText(), text, std::move(label));
    MoveTo(before, false);
}

} // namespace next
