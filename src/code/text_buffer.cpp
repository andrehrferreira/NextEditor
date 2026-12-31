#include "code/text_buffer.h"
#include "platform/files.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <iterator>
#include <numeric>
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

bool IsSame(std::string_view a, std::string_view b, bool matchesCase) {
    const auto lower = [](char letter) { return std::tolower(static_cast<unsigned char>(letter)); };
    return matchesCase ? a == b : std::ranges::equal(a, b, {}, lower, lower);
}

size_t FindIn(std::string_view text, std::string_view piece, size_t at, bool matchesCase) {
    if (matchesCase) return text.find(piece, at);
    for (; at + piece.size() <= text.size(); ++at)
        if (IsSame(text.substr(at, piece.size()), piece, false)) return at;
    return std::string_view::npos;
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
    if (!m_isInEach) m_others.clear(), LeavePairs();
    m_joinTyping = m_onlyWords = false;
    wantedColumn = -1;
    isAtRowEnd = false;
}

void TextBuffer::LeavePairs() {
    const auto isIn = [](const Part& pair, Position place) { return place > pair.from && place <= pair.to; };
    std::erase_if(m_pairs, [&](const Part& pair) { return !isIn(pair, cursor) && std::ranges::none_of(m_others, [&](const Caret& caret) { return isIn(pair, caret.cursor); }); });
}

void TextBuffer::Move(Movement movement, bool extend, int page) {
    if (IsForAll()) return ForEach([&] { Move(movement, extend, page); });
    const std::string& line = m_lines[Index(cursor.line)];
    Position to = cursor;
    const auto vertical = [&](int lines) {
        const int column = wantedColumn >= 0 ? wantedColumn : cursor.column;
        MoveTo({cursor.line + lines, column}, extend);
        wantedColumn = column;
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
    MoveTo({}, false);
    MoveTo(EndOfText(), true);
}

void TextBuffer::SelectWordAt(Position position) {
    position = Clamp(position);
    const std::string& line = m_lines[Index(position.line)];
    int from = position.column, to = position.column;
    while (from > 0 && IsWord(line[Index(from - 1)])) --from;
    while (to < Size(line) && IsWord(line[Index(to)])) ++to;
    MoveTo({position.line, from}, false);
    MoveTo({position.line, to}, true);
}

void TextBuffer::SelectLineAt(int line) {
    MoveTo({line, 0}, false);
    MoveTo(line + 1 < static_cast<int>(m_lines.size()) ? Position{line + 1, 0} : EndOfText(), true);
}

std::optional<TextBuffer::Part> TextBuffer::BracketsAt(Position place, int most) const {
    constexpr std::string_view kOpen = "([{", kClose = ")]}";
    const std::string& line = m_lines[Index(place.line)];
    for (const int column : {place.column, place.column - 1}) {
        if (column < 0 || column >= Size(line)) continue;
        const char letter = line[Index(column)];
        const size_t open = kOpen.find(letter), close = kClose.find(letter);
        if (open == std::string_view::npos && close == std::string_view::npos) continue;
        const int direction = open != std::string_view::npos ? 1 : -1;
        const char other = direction > 0 ? kClose[open] : kOpen[close];
        int depth = 0;
        for (Position at{place.line, column}; at.line >= 0 && at.line < static_cast<int>(m_lines.size());) {
            const std::string& current = m_lines[Index(at.line)];
            for (; at.column >= 0 && at.column < Size(current); at.column += direction) {
                if (--most < 0) return {};
                depth += current[Index(at.column)] == letter ? 1 : current[Index(at.column)] == other ? -1 : 0;
                if (depth == 0) return Part{{place.line, column}, at};
            }
            at.line += direction;
            if (at.line >= 0 && at.line < static_cast<int>(m_lines.size())) at.column = direction > 0 ? 0 : Size(m_lines[Index(at.line)]) - 1;
        }
    }
    return {};
}

// ─── More cursors ───────────────────────────────────────────────────────────

std::vector<Caret> TextBuffer::Carets() const {
    std::vector<Caret> carets{First()};
    carets.insert(carets.end(), m_others.begin(), m_others.end());
    return carets;
}

void TextBuffer::SetFirst(const Caret& caret) { cursor = caret.cursor, anchor = caret.anchor, wantedColumn = caret.wantedColumn, isAtRowEnd = caret.isAtRowEnd; }

bool TextBuffer::HasAnySelection() const { return HasSelection() || std::ranges::any_of(m_others, &Caret::HasSelection); }

/// Two that touch become one that has the place of the older one. Two selections side by side stay.
void TextBuffer::SetCarets(const std::vector<Caret>& carets) {
    std::vector<size_t> order(carets.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::ranges::sort(order, {}, [&](size_t at) { return std::pair(carets[at].Start(), at); });
    std::vector<std::pair<size_t, Caret>> kept;
    for (const size_t at : order) {
        const Caret& next = carets[at];
        if (kept.empty() || next.Start() > kept.back().second.End() || (next.Start() == kept.back().second.End() && next.HasSelection() && kept.back().second.HasSelection())) {
            kept.emplace_back(at, next);
            continue;
        }
        auto& [older, last] = kept.back();
        const Position from = last.Start(), to = std::max(last.End(), next.End());
        if (next.HasSelection() == last.HasSelection() ? at < older : next.HasSelection()) last = next;
        older = std::min(older, at);
        const bool isBackwards = last.cursor < last.anchor;
        last.cursor = isBackwards ? from : to, last.anchor = isBackwards ? to : from;
    }
    std::ranges::sort(kept, {}, &std::pair<size_t, Caret>::first);
    SetFirst(kept.front().second);
    m_others.clear();
    for (const auto& [at, caret] : kept | std::views::drop(1)) m_others.push_back(caret);
    LeavePairs();
    m_joinTyping = m_onlyWords = false;
}

void TextBuffer::BeginEach(bool joins) {
    m_before = Carets();
    m_isInEach = true;
    m_goesOn = joins;
}

void TextBuffer::EndEach(const std::vector<Caret>& carets) {
    m_isInEach = false;
    SetCarets(carets);
    if (std::exchange(m_goesOn, false)) m_undo.back().after = Carets();
}

void TextBuffer::ForEach(const std::function<void()>& act, bool joins) {
    if (!IsForAll()) return act();
    std::vector<Caret> carets = Carets();
    std::vector<size_t> order(carets.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::ranges::sort(order, {}, [&](size_t at) { return carets[at].Start(); });
    BeginEach(joins);
    // The changes above a cursor move it: all lines by `lines`, the letters after the last change in its line by `columns`, and what
    // was in the place of that change goes to its end.
    int lines = 0, columns = 0;
    Position changed{-1, 0}, end;
    const auto now = [&](Position place) {
        if (place < changed) return end;
        return Position{place.line + lines, place.column + (place.line == changed.line ? columns : 0)};
    };
    for (size_t i = 0; i < order.size(); ++i) {
        Caret& caret = carets[order[i]];
        const bool isGone = !caret.HasSelection() && caret.cursor < changed; // the change of another one took its place
        caret.cursor = now(caret.cursor), caret.anchor = now(caret.anchor);
        if (isGone) continue;
        SetFirst(caret);
        m_spliced.reset();
        act();
        caret = First();
        if (!m_spliced) continue;
        const auto& [from, to, last] = *m_spliced;
        for (size_t before = i; before-- > 0 && carets[order[before]].End() > from;) // it took away what was before the cursor
            for (Position* place : {&carets[order[before]].cursor, &carets[order[before]].anchor}) *place = std::min(*place, from);
        const int line = to.line - lines, moved = line == changed.line ? columns : 0;
        changed = std::max(changed, Position{line, to.column - moved});
        columns = moved + last.column - to.column;
        lines += last.line - to.line;
        end = last;
    }
    EndEach(carets);
}

void TextBuffer::ForLines(const std::function<void()>& act, bool joinsNeighbours) {
    std::vector<Caret> carets = Carets();
    struct Group {
        int first = 0, last = 0;
        std::vector<Caret*> carets;
    };
    std::vector<Group> groups;
    std::vector<Caret*> order;
    for (Caret& caret : carets) order.push_back(&caret);
    std::ranges::sort(order, {}, [](const Caret* caret) { return caret->Start(); });
    for (Caret* caret : order) {
        SetFirst(*caret);
        const auto [first, last] = ChosenLines();
        if (groups.empty() || first > groups.back().last + joinsNeighbours) groups.push_back({first, last, {}});
        groups.back().last = std::max(groups.back().last, last);
        groups.back().carets.push_back(caret);
    }
    SetFirst(carets.front());
    BeginEach(false);
    int added = 0; // lines, by the groups above
    for (const Group& group : groups) {
        const int count = static_cast<int>(m_lines.size());
        const auto fromEnd = [&](Position place) { return Size(m_lines[Index(place.line + added)]) - place.column; };
        std::vector<std::pair<int, int>> ends; // the letters after a place in its line, which stay when the start of the line changes
        for (const Caret* caret : group.carets) ends.emplace_back(fromEnd(caret->cursor), fromEnd(caret->anchor));
        const bool isOne = group.first == group.last;
        cursor = isOne ? Position{group.first + added, group.carets.front()->cursor.column} : EndOf(group.last + added);
        anchor = isOne ? cursor : Position{group.first + added, 0};
        const int line = cursor.line;
        act();
        const int more = static_cast<int>(m_lines.size()) - count, moved = added + cursor.line - line;
        const auto after = [&](Position place, int letters) {
            const int at = std::min(place.line + moved, static_cast<int>(m_lines.size()) - 1);
            return Clamp({at, std::max(0, Size(m_lines[Index(at)]) - letters)});
        };
        for (size_t i = 0; i < group.carets.size(); ++i) {
            if (more < 0) *group.carets[i] = {cursor, cursor}; // they are one line now
            else *group.carets[i] = {after(group.carets[i]->cursor, ends[i].first), after(group.carets[i]->anchor, ends[i].second)};
        }
        added += more;
    }
    EndEach(carets);
}

void TextBuffer::ToggleCaret(Position position) {
    position = Clamp(position);
    std::vector<Caret> carets = Carets();
    const auto isThere = [&](const Caret& caret) { return caret.Start() <= position && position <= caret.End(); };
    if (carets.size() == 1 || std::erase_if(carets, isThere) == 0) carets.push_back({position, position});
    SetCarets(carets.empty() ? std::vector<Caret>{{position, position}} : carets);
}

std::optional<Caret> TextBuffer::FindSame(const std::vector<std::string>& pieces, Position from, bool matchesCase) const {
    const auto isSame = [&](std::string_view a, std::string_view b) { return IsSame(a, b, matchesCase); };
    const auto isWhole = [&](const Caret& found) {
        const std::string &first = m_lines[Index(found.anchor.line)], &last = m_lines[Index(found.cursor.line)];
        return !m_onlyWords || ((found.anchor.column == 0 || !IsWord(first[Index(found.anchor.column - 1)])) && (found.cursor.column == Size(last) || !IsWord(last[Index(found.cursor.column)])));
    };
    const std::string &head = pieces.front(), &tail = pieces.back();
    const int more = static_cast<int>(pieces.size()) - 1;
    for (int line = from.line; line + more < static_cast<int>(m_lines.size()); ++line) {
        const std::string& text = m_lines[Index(line)];
        size_t at = line == from.line ? Index(from.column) : 0;
        if (more > 0) { // it goes from the end of this line to the start of the last one
            const bool isThere = text.size() >= at + head.size() && isSame(std::string_view(text).substr(text.size() - head.size()), head) &&
                                 isSame(std::string_view(m_lines[Index(line + more)]).substr(0, tail.size()), tail) && std::equal(pieces.begin() + 1, pieces.end() - 1, m_lines.begin() + line + 1, isSame);
            if (isThere) return Caret{{line + more, Size(tail)}, {line, Size(text) - Size(head)}};
            continue;
        }
        for (; (at = FindIn(text, head, at, matchesCase)) != std::string::npos; ++at)
            if (const Caret found{{line, static_cast<int>(at) + Size(head)}, {line, static_cast<int>(at)}}; isWhole(found)) return found;
    }
    return {};
}

void TextBuffer::SelectNext(bool matchesCase) {
    std::vector<Caret> carets = Carets();
    if (std::ranges::any_of(carets, [](const Caret& caret) { return !caret.HasSelection(); })) {
        ForEach([&] {
            if (!HasSelection()) SelectWordAt(cursor);
        });
        m_onlyWords = HasAnySelection();
        return;
    }
    matchesCase |= m_onlyWords;
    const std::string text = TextBetween(carets.back().Start(), carets.back().End());
    if (std::ranges::any_of(carets, [&](const Caret& caret) { return !IsSame(TextBetween(caret.Start(), caret.End()), text, matchesCase); })) return;
    const std::vector<std::string> pieces = SplitLines(text);
    std::optional<Caret> found = FindSame(pieces, carets.back().End(), matchesCase);
    if (!found) found = FindSame(pieces, {}, matchesCase);
    if (!found || carets.size() >= kMostCarets) return;
    const auto touches = [&](const Caret& caret) { return caret.Start() < found->End() && found->Start() < caret.End(); };
    if (std::ranges::any_of(carets, touches)) return; // around the end, and all of them are chosen
    carets.push_back(*found);
    const bool onlyWords = m_onlyWords;
    SetCarets(carets);
    m_onlyWords = onlyWords;
}

bool TextBuffer::SelectAllSame(bool matchesCase) {
    if (!Newest().HasSelection()) {
        SelectWordAt(Newest().cursor);
        m_onlyWords = true;
    }
    const Caret chosen = Newest();
    if (!chosen.HasSelection()) return true;
    const bool onlyWords = m_onlyWords;
    matchesCase |= onlyWords;
    const std::vector<std::string> pieces = SplitLines(TextBetween(chosen.Start(), chosen.End()));
    std::vector<Caret> carets{chosen};
    bool hasAll = true;
    for (std::optional<Caret> found = FindSame(pieces, {}, matchesCase); found; found = FindSame(pieces, found->End(), matchesCase)) {
        if (found->Start() < chosen.End() && chosen.Start() < found->End()) continue;
        if (!(hasAll = carets.size() < kMostCarets)) break;
        carets.push_back(*found);
    }
    SetCarets(carets);
    m_onlyWords = onlyWords;
    return hasAll;
}

std::string TextBuffer::CopiedText() const {
    std::vector<Caret> carets = Carets();
    std::ranges::sort(carets, {}, &Caret::Start);
    std::string text;
    if (HasAnySelection()) {
        std::erase_if(carets, [](const Caret& caret) { return !caret.HasSelection(); });
        for (size_t i = 0; i < carets.size(); ++i) text += (i ? "\n" : "") + TextBetween(carets[i].Start(), carets[i].End());
        return text;
    }
    int copied = -1;
    for (const Caret& caret : carets)
        if (const int line = caret.cursor.line; std::exchange(copied, line) != line) text += TextBetween({line, 0}, line + 1 < static_cast<int>(m_lines.size()) ? Position{line + 1, 0} : EndOfText());
    return text;
}

void TextBuffer::Cut() {
    if (!HasAnySelection()) ForEach([&] { SelectLineAt(cursor.line); });
    ForEach([&] {
        if (HasSelection()) Erase(false, false);
    });
}

void TextBuffer::Paste(std::string_view text) {
    if (!IsForAll()) return Replace(SelectionStart(), SelectionEnd(), text, "Paste");
    std::vector<std::string> lines = SplitLines(text);
    if (lines.size() == m_others.size() + 2 && lines.back().empty()) lines.pop_back();
    const bool hasOneForEach = lines.size() == m_others.size() + 1;
    size_t next = 0;
    ForEach([&] { Replace(SelectionStart(), SelectionEnd(), hasOneForEach ? lines[next++] : text, "Paste"); });
}

// ─── Changes ────────────────────────────────────────────────────────────────

Position TextBuffer::Splice(Position from, Position to, std::string_view text) {
    m_changed.first = std::min(m_changed.first, from.line);
    m_changed.after = std::min(m_changed.after, static_cast<int>(m_lines.size()) - 1 - to.line);
    std::vector<std::string> added = SplitLines(text);
    const size_t first = Index(from.line), gone = Index(to.line - from.line + 1), kept = std::min(gone, added.size());
    const std::string head = m_lines[Index(from.line)].substr(0, Index(from.column));
    const std::string tail = m_lines[Index(to.line)].substr(Index(to.column));
    const Position end{from.line + static_cast<int>(added.size()) - 1, (added.size() == 1 ? from.column : 0) + Size(added.back())};
    added.front() = head + added.front();
    added.back() += tail;
    // Only the difference moves the lines below, of which there can be a million.
    const auto place = std::move(added.begin(), added.begin() + static_cast<std::ptrdiff_t>(kept), m_lines.begin() + static_cast<std::ptrdiff_t>(first));
    if (gone > kept) m_lines.erase(place, place + static_cast<std::ptrdiff_t>(gone - kept));
    else m_lines.insert(place, std::make_move_iterator(added.begin() + static_cast<std::ptrdiff_t>(kept)), std::make_move_iterator(added.end()));
    m_spliced = {from, to, end};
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
    if (!m_goesOn) m_undo.push_back({std::move(label), {}, m_isInEach ? m_before : Carets(), {}, m_revision});
    m_goesOn = m_isInEach;
    if (!m_isInEach) m_others.clear();
    Edit edit{from, TextBetween(from, to), ""};
    cursor = anchor = Splice(from, to, text);
    edit.inserted = TextBetween(from, cursor);
    m_undo.back().edits.push_back(std::move(edit));
    m_redo.clear();
    m_revision = ++m_lastRevision;
    m_joinTyping = m_onlyWords = isAtRowEnd = false;
    wantedColumn = -1;
}

bool TextBuffer::ReplaceMany(std::vector<TextChange> changes, const std::string& label) {
    for (TextChange& each : changes) each.from = Clamp(each.from), each.to = std::max(each.from, Clamp(each.to));
    std::ranges::stable_sort(changes, {}, [](const TextChange& each) { return std::pair(each.from, each.to); }); // what only adds goes before what takes the place of the text there
    for (size_t i = 1; i < changes.size(); ++i)
        if (changes[i].from < changes[i - 1].to) return false;
    if (changes.empty()) return false;
    std::vector<Caret> carets = Carets();
    BeginEach(false);
    for (const TextChange& each : changes | std::views::reverse) { // from the bottom up, so that the places above stay right
        Replace(each.from, each.to, each.text, label);
        const auto [from, to, end] = *m_spliced;
        for (Caret& caret : carets) {
            for (Position* place : {&caret.cursor, &caret.anchor})
                if (*place >= to) *place = {place->line - to.line + end.line, place->line == to.line ? place->column - to.column + end.column : place->column};
                else if (*place > from) *place = end;
            caret.wantedColumn = -1, caret.isAtRowEnd = false;
        }
    }
    EndEach(carets);
    return true;
}

void TextBuffer::Swap(std::vector<Step>& from, std::vector<Step>& to) {
    if (from.empty()) return;
    Step step = std::move(from.back());
    from.pop_back();
    Position after;
    std::ranges::reverse(step.edits); // the last one was made in the text of the ones before it
    for (Edit& edit : step.edits) {
        const std::vector<std::string> lines = SplitLines(edit.inserted);
        const Position end{edit.from.line + static_cast<int>(lines.size()) - 1, (lines.size() == 1 ? edit.from.column : 0) + Size(lines.back())};
        after = Splice(edit.from, end, edit.removed);
        std::swap(edit.removed, edit.inserted);
    }
    const std::vector<Caret> now = Carets();
    if (&from == &m_undo) SetCarets(step.before);
    else if (step.after.empty()) SetCarets({{after, after}});
    else SetCarets(step.after);
    step.before = now;
    std::swap(step.revisionBefore, m_revision);
    to.push_back(std::move(step));
}

void TextBuffer::Type(std::string_view text) {
    const bool joins = m_joinTyping && !m_isInEach && !HasAnySelection() && !m_undo.empty() && text != " ";
    if (IsForAll()) {
        ForEach([&] { Replace(SelectionStart(), SelectionEnd(), text, "Typing"); }, joins);
    } else if (joins) {
        cursor = anchor = Splice(cursor, cursor, text);
        m_undo.back().edits.back().inserted += text;
        m_revision = ++m_lastRevision;
    } else {
        Replace(SelectionStart(), SelectionEnd(), text, "Typing");
    }
    m_joinTyping = text.size() < 5 && text.find('\n') == std::string_view::npos;
}

void TextBuffer::TypePair(char open, std::string_view closing) {
    if (IsForAll()) return ForEach([&] { TypePair(open, closing); });
    Replace(cursor, cursor, open + std::string(closing), "Typing");
    const int size = static_cast<int>(closing.size());
    cursor.column -= size;
    anchor = cursor;
    // The last of three quotes at the left goes with the first one at the right.
    for (int i = size - 1; i >= 0; --i)
        if (cursor.column > i) m_pairs.push_back({{cursor.line, cursor.column - 1 - i}, {cursor.line, cursor.column + i}});
}

bool TextBuffer::TypeOver(char closing) {
    const auto canGo = [&](const Caret& caret) { return !caret.HasSelection() && std::ranges::contains(m_pairs, caret.cursor, &Part::to) && m_lines[Index(caret.cursor.line)][Index(caret.cursor.column)] == closing; };
    if (!canGo(First()) || !std::ranges::all_of(m_others, canGo)) return false;
    ForEach([&] { MoveTo({cursor.line, cursor.column + 1}, false); });
    return true;
}

void TextBuffer::Surround(char open, char closing) {
    if (IsForAll()) return ForEach([&] { Surround(open, closing); });
    Position from = SelectionStart(), to = SelectionEnd();
    const bool isBackwards = cursor < anchor;
    Replace(from, to, open + TextBetween(from, to) + closing, "Surround");
    if (to.line == from.line) ++to.column;
    ++from.column;
    anchor = isBackwards ? to : from;
    cursor = isBackwards ? from : to;
}

void TextBuffer::NewLine() {
    if (IsForAll()) return ForEach([&] { NewLine(); });
    const Position from = SelectionStart(), to = SelectionEnd();
    const std::string before = m_lines[Index(from.line)].substr(0, Index(from.column)), after = m_lines[Index(to.line)].substr(Index(to.column));
    const std::string start = "\n" + before.substr(0, std::min(before.find_first_not_of(' '), before.size()));
    const bool isInPair = !before.empty() && !after.empty() && std::ranges::contains(std::array{"()", "[]", "{}"}, std::string{before.back(), after.front()});
    Replace(from, to, start + (OpensBlock(before) ? OneIndent() : "") + (isInPair ? start : ""), "New line");
    if (isInPair) cursor = anchor = EndOf(cursor.line - 1);
}

void TextBuffer::Erase(bool forward, bool wholeWord) {
    if (IsForAll()) return ForEach([&] { Erase(forward, wholeWord); });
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
    if (IsForAll()) return ForLines([&] { Indent(less); }, false);
    const auto [first, last] = ChosenLines();
    std::vector<std::string> lines(m_lines.begin() + first, m_lines.begin() + last + 1);
    for (std::string& line : lines) {
        if (less) line.erase(0, std::min({line.find_first_not_of(' '), OneIndent().size(), line.size()}));
        else if (!line.empty()) line.insert(0, OneIndent());
    }
    ReplaceLines(first, last, lines, less ? "Indent less" : "Indent");
}

void TextBuffer::ToggleComment(std::string_view mark) {
    if (IsForAll()) return ForLines([&] { ToggleComment(mark); }, false);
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
    if (IsForAll()) return ForLines([&] { CopyLines(direction); }, false);
    const auto [first, last] = ChosenLines();
    const Position oldCursor = cursor, oldAnchor = anchor, end = EndOf(last);
    Replace(end, end, "\n" + TextBetween({first, 0}, end), "Copy line");
    const int lines = direction > 0 ? last - first + 1 : 0;
    cursor = Lower(oldCursor, lines);
    anchor = Lower(oldAnchor, lines);
}

void TextBuffer::MoveLines(int direction) {
    if (IsForAll()) return ForLines([&] { MoveLines(direction); }, true);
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
    if (IsForAll()) return ForLines([&] { JoinLines(); }, true);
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
    if (IsForAll()) return ForLines([&] { SortLines(descending); }, true);
    if (m_isInEach && !HasSelection()) return; // a line alone is not all the text here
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
