#include "code/text_find.h"
#include <algorithm>

namespace next {
namespace {

/// Bytes that are looked at in the frame itself. A regular expression takes a hundred times longer than a plain text.
constexpr size_t kInFrame = 1 << 20;
constexpr size_t kRegexInFrame = 1 << 12;
/// A regular expression can need the square of the length of a line, so it leaves out the lines that no person wrote.
constexpr size_t kLongestRegexLine = 10000;

constexpr const char* kWrongRegex = "This is not a valid regular expression";
constexpr const char* kSlowRegex = "This regular expression takes too long";

size_t Index(int value) { return static_cast<size_t>(value); }

} // namespace

void TextFind::Ask(const TextQuery& query) {
    if (query == m_query) return;
    Stop();
    m_query = query;
    m_matches.clear();
    m_problem.clear();
    m_finder.reset();
    m_from = 0, m_to = m_count;
    if (query.text.empty()) return;
    try {
        m_finder = std::make_shared<const TextFinder>(query);
    } catch (const std::regex_error&) {
        m_problem = kWrongRegex;
    }
}

void TextFind::Follow(ChangedLines changed) {
    const int count = static_cast<int>(m_buffer.Lines().size());
    if (changed.first < count) {
        // The lines from `first` on, up to the ones at the end that are as before, which only moved.
        const int before = m_count - changed.after, now = count - changed.after, moved = count - m_count;
        std::erase_if(m_matches, [&](const Match& match) { return match.at.line >= changed.first && match.at.line < before; });
        for (Match& match : m_matches)
            if (match.at.line >= before) match.at.line += moved;
        const bool isWaiting = m_from < m_to;
        m_from = isWaiting ? std::min(m_from, changed.first) : changed.first;
        m_to = isWaiting && m_to >= before ? m_to + moved : now;
        Stop();
    }
    m_count = count;
    if (std::optional<Found> found = m_searching.Take()) Take(std::move(*found));
    if (m_finder && m_from < m_to && !m_searching.IsWorking()) Search();
}

void TextFind::Stop() {
    if (m_isOld) *m_isOld = true;
    m_isOld.reset();
    m_searching.Drop();
}

void TextFind::Search() {
    std::vector<std::string_view> pieces;
    size_t size = 0;
    for (int line = m_from; line < m_to; ++line) size += pieces.emplace_back(PieceOf(line)).size();
    const bool skipsLong = m_query.isRegex;
    const auto search = [finder = m_finder, skipsLong](const auto& lines, const std::atomic<bool>* isOld) {
        Found found;
        try {
            for (size_t i = 0; i < lines.size() && !(isOld && *isOld); ++i) {
                if (skipsLong && lines[i].size() > kLongestRegexLine) continue;
                for (const auto& [at, length] : finder->Find(lines[i])) found.matches.push_back({{static_cast<int>(i), static_cast<int>(at)}, static_cast<int>(length)});
            }
        } catch (const std::regex_error&) {
            found = {{}, kSlowRegex}; // it is valid, but one line needs more steps than the library gives
        }
        return found;
    };
    if (size <= (m_query.isRegex ? kRegexInFrame : kInFrame)) return Take(search(pieces, nullptr));
    m_isOld = std::make_shared<std::atomic<bool>>(false);
    m_searching.Start([search, isOld = m_isOld, lines = std::vector<std::string>(pieces.begin(), pieces.end())] { return search(lines, isOld.get()); });
}

void TextFind::Take(Found found) {
    if (!found.problem.empty()) {
        m_problem = std::move(found.problem);
        m_matches.clear();
        return m_finder.reset();
    }
    for (Match& match : found.matches) {
        match.at.line += m_from;
        match.at.column += RoomIn(match.at.line)->first;
    }
    std::erase_if(m_matches, [&](const Match& match) { return match.at.line >= m_from && match.at.line < m_to; });
    m_matches.insert(std::ranges::lower_bound(m_matches, Position{m_from, 0}, {}, &Match::at), found.matches.begin(), found.matches.end());
    m_from = m_to = 0;
}

// ─── The part ───────────────────────────────────────────────────────────────

void TextFind::KeepInSelection(bool keep) {
    if (keep == IsInSelection() && !keep) return;
    m_buffer.part.reset();
    if (keep && m_buffer.HasSelection()) {
        TextBuffer::Part part{m_buffer.SelectionStart(), m_buffer.SelectionEnd()};
        // Whole lines end at the start of the next one, which is not meant.
        if (part.to.column == 0 && part.to.line > part.from.line) part.to = {part.to.line - 1, static_cast<int>(m_buffer.Lines()[Index(part.to.line - 1)].size())};
        m_buffer.part = part;
    }
    Stop();
    m_matches.clear();
    m_from = 0, m_to = m_count;
}

std::optional<std::pair<int, int>> TextFind::RoomIn(int line) const {
    const int size = static_cast<int>(m_buffer.Lines()[Index(line)].size());
    if (!m_buffer.part) return std::pair(0, size);
    const auto& [from, to] = *m_buffer.part;
    if (line < from.line || line > to.line) return {};
    const int start = line == from.line ? from.column : 0;
    return std::pair(start, (line == to.line ? to.column : size) - start);
}

std::string_view TextFind::PieceOf(int line) const {
    const auto room = RoomIn(line);
    return room ? std::string_view(m_buffer.Lines()[Index(line)]).substr(Index(room->first), Index(room->second)) : std::string_view();
}

// ─── The matches ────────────────────────────────────────────────────────────

const TextFind::Match* TextFind::Beside(int direction) const {
    if (m_matches.empty()) return nullptr;
    const Position from = m_buffer.SelectionStart();
    const auto place = direction > 0 ? std::ranges::upper_bound(m_matches, from, {}, &Match::at) : std::ranges::lower_bound(m_matches, from, {}, &Match::at);
    if (direction < 0) return place == m_matches.begin() ? &m_matches.back() : &*std::prev(place);
    return place == m_matches.end() ? &m_matches.front() : &*place;
}

size_t TextFind::Selected() const {
    const auto found = std::ranges::lower_bound(m_matches, m_buffer.SelectionStart(), {}, &Match::at);
    const bool isSelected = found != m_matches.end() && found->at == m_buffer.SelectionStart() && found->End() == m_buffer.SelectionEnd();
    return isSelected ? static_cast<size_t>(found - m_matches.begin()) + 1 : 0;
}

void TextFind::Replace(const std::string& with) {
    const size_t number = Selected();
    if (!number) return;
    const Match match = m_matches[number - 1];
    const size_t at = Index(match.at.column - RoomIn(match.at.line)->first);
    m_buffer.Replace(match.at, match.End(), m_finder->NewText(PieceOf(match.at.line), at, Index(match.size), with), "Replace " + m_query.text);
}

void TextFind::ReplaceAll(const std::string& with) {
    if (m_matches.empty() || IsWorking()) return;
    // From the first line with a match to the last one, so that the step of undo has no more than that.
    const int first = m_matches.front().at.line, last = m_matches.back().at.line;
    const Position from{first, RoomIn(first)->first}, to{last, RoomIn(last)->first + RoomIn(last)->second};
    std::vector<TextMatch> places;
    places.reserve(m_matches.size());
    for (const Match& match : m_matches) {
        TextMatch place;
        place.line = match.at.line - first + 1;
        place.at = Index(match.at.column - RoomIn(match.at.line)->first);
        place.size = Index(match.size);
        place.whole = !places.empty() && places.back().line == place.line ? places.back().whole : std::make_shared<const std::string>(PieceOf(match.at.line));
        places.push_back(std::move(place));
    }
    const std::string before = m_buffer.TextBetween(from, to), after = ReplaceMatches(*m_finder, before, places, with).text;
    if (after == before) return;
    const Position cursor = m_buffer.cursor;
    m_buffer.Replace(from, to, after, "Replace " + m_query.text);
    m_buffer.MoveTo(cursor, false);
}

} // namespace next
