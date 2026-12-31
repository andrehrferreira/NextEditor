#include "code/blocks.h"
#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace next {
namespace {

/// Empty lines are looked past up to here, so that many of them cost nothing.
constexpr int kFarthest = 500;
/// A guide goes up and down to here and not further, so that a move of the cursor costs the same in a block of any length.
constexpr int kLongestGuide = 10000;

/// Whether a row may begin at this letter: after a space or a sign, before what opens something, and between wide letters.
bool CanBreak(std::string_view line, size_t at, int (*columnsOf)(std::string_view, size_t)) {
    constexpr std::string_view kAfter = " )]}?|/&.,;", kBefore = "([{+", kJoiner = "\xE2\x80\x8D";
    const char before = line[at - 1], next = line[at];
    if (next == ' ' || (static_cast<unsigned char>(next) & 0xC0) == 0x80) return false;
    const int columns = static_cast<unsigned char>(next) < 0x80 ? 1 : columnsOf(line, at);
    if (columns == 0 || line.substr(0, at).ends_with(kJoiner)) return false;
    if (kAfter.contains(before)) return !kAfter.contains(next);
    return !kBefore.contains(before) && (columns > 1 || kBefore.contains(next));
}

/// Spaces before the text of a line, -1 for one that has no text.
int IndentOf(const std::string& line) {
    const size_t text = line.find_first_not_of(' ');
    return text == std::string::npos ? -1 : static_cast<int>(text);
}

/// The indent of the first line with text from `line` on in a direction, -1 when none is near.
int IndentBeside(const std::vector<std::string>& lines, int line, int direction) {
    for (int left = kFarthest; left > 0 && line >= 0 && line < static_cast<int>(lines.size()); --left, line += direction)
        if (const int indent = IndentOf(lines[static_cast<size_t>(line)]); indent >= 0) return indent;
    return -1;
}

/// Closes at the last line with text before one that is not further to the right.
std::vector<Fold> FoldsByIndent(const std::vector<std::string>& lines) {
    std::vector<Fold> found;
    std::vector<std::pair<int, int>> open; // the indent and the line
    int last = 0;
    const auto close = [&](int indent) {
        for (; !open.empty() && open.back().first >= indent; open.pop_back())
            if (last > open.back().second) found.push_back({open.back().second, last});
    };
    for (int line = 0; line < static_cast<int>(lines.size()); ++line) {
        const int indent = IndentOf(lines[static_cast<size_t>(line)]);
        if (indent < 0) continue;
        close(indent);
        open.emplace_back(indent, line);
        last = line;
    }
    close(0);
    return found;
}

/// Closes before the line with the closing bracket, which stays to be seen.
std::vector<Fold> FoldsByBracket(const Language& language, const std::vector<std::string>& lines) {
    constexpr std::string_view kOpen = "([{", kClose = ")]}";
    std::vector<Fold> found;
    std::vector<std::pair<size_t, int>> open; // the kind and the line
    LineState state;
    for (int line = 0; line < static_cast<int>(lines.size()); ++line) {
        const std::string_view text = lines[static_cast<size_t>(line)];
        for (const Token& token : TokenizeLine(language, text, state)) {
            if (token.kind == TokenKind::String || token.kind == TokenKind::Comment || token.kind == TokenKind::Escape) continue;
            for (const char sign : text.substr(static_cast<size_t>(token.start), static_cast<size_t>(token.length))) {
                if (const size_t opens = kOpen.find(sign); opens != std::string_view::npos) open.emplace_back(opens, line);
                const size_t closes = kClose.find(sign);
                if (closes == std::string_view::npos) continue;
                const auto pair = std::ranges::find(open.rbegin(), open.rend(), closes, &std::pair<size_t, int>::first);
                if (pair == open.rend()) continue; // it closes nothing
                if (line - 1 > pair->second) found.push_back({pair->second, line - 1});
                open.erase(std::prev(pair.base()), open.end());
            }
        }
    }
    return found;
}

} // namespace

int GuidesOf(const std::vector<std::string>& lines, int line, int indent) {
    if (line < 0 || line >= static_cast<int>(lines.size())) return 0;
    const auto steps = [&](int spaces) { return (spaces + indent - 1) / indent; };
    if (const int own = IndentOf(lines[static_cast<size_t>(line)]); own >= 0) return steps(own);
    const int above = IndentBeside(lines, line, -1), below = IndentBeside(lines, line, 1);
    if (above < 0 || below < 0) return 0;
    return above == below ? steps(below) : 1 + std::min(above, below) / indent; // it is still inside of the block that begins or ends there
}

Guide GuideAround(const std::vector<std::string>& lines, int line, int indent) {
    const int own = GuidesOf(lines, line, indent);
    const bool opens = GuidesOf(lines, line + 1, indent) > own, closes = !opens && GuidesOf(lines, line - 1, indent) > own;
    Guide guide{opens || closes ? own : own - 1, line + opens - closes, line + opens - closes};
    if (guide.step < 0) return {};
    const auto isInside = [&](int at) {
        if (at < 0 || at >= static_cast<int>(lines.size())) return false;
        const int spaces = IndentOf(lines[static_cast<size_t>(at)]);
        return spaces < 0 || spaces > guide.step * indent;
    };
    while (line - guide.first < kLongestGuide && isInside(guide.first - 1)) --guide.first;
    while (guide.last - line < kLongestGuide && isInside(guide.last + 1)) ++guide.last;
    return guide;
}

std::vector<Fold> FindFolds(const Language& language, const std::vector<std::string>& lines) {
    std::vector<Fold> found = language.foldsByIndent ? FoldsByIndent(lines) : FoldsByBracket(language, lines);
    std::ranges::sort(found, {}, [](const Fold& fold) { return std::pair(fold.first, -fold.last); }); // the longest of a line comes first
    const auto others = std::ranges::unique(found, {}, &Fold::first);
    found.erase(others.begin(), others.end());
    return found;
}

int HangOf(std::string_view line, int columns) { return static_cast<int>(std::min(line.find_first_not_of(' '), static_cast<size_t>(columns / 2))); }

std::vector<int> BreaksOf(std::string_view line, int columns, int (*columnsOf)(std::string_view line, size_t at)) {
    std::vector<int> breaks;
    if (line.size() <= static_cast<size_t>(columns)) return breaks; // no letter has more columns than bytes
    const bool isPlain = std::ranges::all_of(line, [](char letter) { return static_cast<unsigned char>(letter) < 0x80; });
    const size_t text = std::min(line.find_first_not_of(' '), line.size());
    int room = columns;
    breaks.reserve(line.size() / static_cast<size_t>(columns) + 1);
    for (size_t start = 0;;) {
        size_t end = isPlain ? std::min(start + static_cast<size_t>(room), line.size()) : start;
        for (int left = room; !isPlain && end < line.size();) {
            left -= columnsOf(line, end);
            if (left < 0 && end > start) break;
            do ++end;
            while (end < line.size() && (static_cast<unsigned char>(line[end]) & 0xC0) == 0x80);
        }
        if (end < line.size() && line[end] == ' ' && !line.substr(end + 1).starts_with(' ')) ++end; // nobody sees one space more
        if (end == line.size()) return breaks;
        const size_t least = std::max(start, text); // no row of the indent alone
        size_t at = end;
        while (at > least && !CanBreak(line, at, columnsOf)) --at;
        start = at > least ? at : end;
        breaks.push_back(static_cast<int>(start));
        room = columns - HangOf(line, columns);
    }
}

// ─── Folds ──────────────────────────────────────────────────────────────────

void Folds::Wrap(std::function<std::vector<int>(int line)> breaksOf) {
    m_breaksOf = std::move(breaksOf);
    m_breaks.resize(IsWrapped() ? static_cast<size_t>(m_count) : 0);
    for (int line = 0; line < static_cast<int>(m_breaks.size()); ++line) m_breaks[static_cast<size_t>(line)] = m_breaksOf(line);
    Count();
}

void Folds::Follow(ChangedLines changed, int count) {
    const int added = count - std::exchange(m_count, count), after = m_count - added - changed.after; // the first line after the change, as it was
    if (changed.first >= count) return;
    if (IsWrapped()) {
        const auto first = m_breaks.begin() + changed.first;
        if (added < 0) m_breaks.erase(first, first - added);
        else m_breaks.insert(first, static_cast<size_t>(added), {});
        for (int line = changed.first; line < after + added; ++line) m_breaks[static_cast<size_t>(line)] = m_breaksOf(line);
        Count();
    }
    if (!added) return;
    std::erase_if(m_folds, [&](const Fold& fold) { return fold.first > changed.first && fold.first < after; });
    for (Fold& fold : m_folds) {
        if (fold.first >= after) fold.first += added;
        if (fold.last >= after) fold.last += added;
        else if (fold.last >= changed.first) fold.last = std::min(fold.last, after + added - 1);
    }
    std::erase_if(m_folds, [](const Fold& fold) { return fold.last <= fold.first; });
    Count();
}

void Folds::Take(std::vector<Fold> found) {
    for (const Fold& old : m_folds) {
        if (!old.isClosed) continue;
        const auto same = std::ranges::lower_bound(found, old.first, {}, &Fold::first);
        if (same != found.end() && same->first == old.first) {
            same->isClosed = true;
            continue;
        }
        // Its first line moved, as when somebody puts another one in the place of it.
        const auto distance = [&](const Fold& fold) { return std::pair(fold.last != old.last, std::abs(fold.first - old.first)); };
        const auto nearest = std::ranges::min_element(found, {}, distance);
        if (nearest != found.end() && nearest->last == old.last) nearest->isClosed = true;
    }
    m_folds = std::move(found);
    Count();
}

const Fold* Folds::At(int line) const {
    const auto found = std::ranges::lower_bound(m_folds, line, {}, &Fold::first);
    return found != m_folds.end() && found->first == line ? &*found : nullptr;
}

const Fold* Folds::Around(int line, bool isClosed) const {
    const Fold* smallest = nullptr;
    for (const Fold& fold : m_folds) {
        if (fold.first > line) break;
        if (fold.last >= line && fold.isClosed == isClosed) smallest = &fold; // one that begins later is inside of the others
    }
    return smallest;
}

void Folds::Set(int line, bool isClosed) {
    const auto found = std::ranges::lower_bound(m_folds, line, {}, &Fold::first);
    if (found != m_folds.end() && found->first == line) found->isClosed = isClosed;
    Count();
}

void Folds::SetAll(bool isClosed) {
    for (Fold& fold : m_folds) fold.isClosed = isClosed;
    Count();
}

void Folds::Show(int line) {
    if (!Hides(line)) return;
    for (Fold& fold : m_folds)
        if (fold.first < line && fold.last >= line) fold.isClosed = false;
    Count();
}

const Folds::Hidden* Folds::Above(int line) const {
    const auto after = std::ranges::upper_bound(m_hidden, line, {}, &Hidden::first);
    return after == m_hidden.begin() ? nullptr : &*std::prev(after);
}

bool Folds::Hides(int line) const {
    const Hidden* above = Above(line);
    return above && line <= above->last;
}

int Folds::RowOf(int line) const {
    const Hidden* above = Above(line);
    if (IsWrapped() && line >= m_count) return m_rows + line - m_count;
    if (IsWrapped()) return m_above[static_cast<size_t>(above && line <= above->last ? above->first - 1 : line)];
    if (!above) return line;
    return line > above->last ? line - above->before - above->Size() : above->first - 1 - above->before;
}

int Folds::PartOf(Position place) const {
    if (!IsWrapped()) return 0;
    const std::vector<int>& breaks = m_breaks[static_cast<size_t>(place.line)];
    return static_cast<int>(std::ranges::upper_bound(breaks, place.column) - breaks.begin());
}

int Folds::LineAt(int row) const {
    if (IsWrapped() && row >= m_rows) return m_count + row - m_rows;
    if (IsWrapped()) return static_cast<int>(std::ranges::upper_bound(m_above, row) - m_above.begin()) - 1;
    const auto after = std::ranges::lower_bound(m_hidden, row, {}, [](const Hidden& hidden) { return hidden.first - 1 - hidden.before; });
    if (after == m_hidden.begin()) return row;
    const Hidden& above = *std::prev(after);
    return row + above.before + above.Size();
}

std::vector<Folds::Lead> Folds::Leads(float top, int most) const {
    std::vector<Lead> leads;
    const int first = LineAt(static_cast<int>(top));
    for (const Fold& fold : m_folds) {
        const float place = static_cast<float>(leads.size());
        if (static_cast<int>(leads.size()) == most) break;
        if (fold.last < first) continue;
        if (static_cast<float>(RowOf(fold.first)) - top >= place) break; // it is there by itself, and so are the ones after it
        if (fold.isClosed || Hides(fold.first)) continue;
        const float last = static_cast<float>(RowOf(fold.last) + (Hides(fold.last) ? 0 : RowsOf(fold.last) - 1)) - top;
        if (last <= place - 1) continue;
        leads.push_back({fold.first, std::min(place, last)});
        if (last < place) break;
    }
    return leads;
}

void Folds::Count() {
    m_hidden.clear();
    for (const Fold& fold : m_folds) {
        if (!fold.isClosed) continue;
        if (m_hidden.empty() || fold.first > m_hidden.back().last) m_hidden.push_back({fold.first + 1, fold.last, HiddenLines()});
        else m_hidden.back().last = std::max(m_hidden.back().last, fold.last);
    }
    m_rows = 0;
    m_above.resize(m_breaks.size());
    auto hidden = m_hidden.begin();
    for (int line = 0; line < static_cast<int>(m_above.size()); ++line) {
        m_above[static_cast<size_t>(line)] = m_rows;
        if (hidden != m_hidden.end() && line > hidden->last) ++hidden;
        if (hidden == m_hidden.end() || line < hidden->first) m_rows += RowsOf(line);
    }
}

} // namespace next
