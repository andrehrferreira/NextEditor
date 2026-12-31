#include "ui/find_text.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>

namespace next {
namespace {

constexpr uintmax_t kLargestFile = 5 * 1024 * 1024;
constexpr size_t kLongestLine = 400;
/// Letters of a long line that stay before the match, so that a narrow side bar shows it.
constexpr size_t kBefore = 26;
constexpr std::string_view kCut = "\u2026";
/// The three bytes that some programs put before a text in UTF-8.
constexpr std::string_view kMark = "\xEF\xBB\xBF";

char Lower(char letter) { return static_cast<char>(std::tolower(static_cast<unsigned char>(letter))); }
bool IsWord(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_' || static_cast<unsigned char>(letter) >= 0x80; }
bool IsInsideLetter(std::string_view text, size_t at) { return at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80; }

/// The matches of a line one after the other, as only libc++ itself can go on in the middle of a line and still know where it
/// starts. A match without any letter counts for nothing.
using LineMatches = std::regex_iterator<std::string_view::const_iterator>;
constexpr auto kNotEmpty = std::regex_constants::match_not_null;

/// The part of a line that is shown for the text found at `at`.
TextMatch ShownPart(int number, const std::shared_ptr<const std::string>& whole, size_t at, size_t size) {
    const std::string_view line = *whole;
    const size_t first = std::min(line.find_first_not_of(" \t"), at);
    if (at - first <= kBefore) return {number, std::string(line.substr(first, kLongestLine)), at - first, size, whole, at};
    size_t start = at - kBefore;
    while (start < at && IsWord(line[start - 1]) && IsWord(line[start])) ++start; // begins with a whole word
    if (start == at) start = at - kBefore;                                         // the match is far inside of one
    while (IsInsideLetter(line, start)) --start;                                   // and never inside of a letter
    return {number, std::string(kCut).append(line.substr(start, kLongestLine)), kCut.size() + at - start, size, whole, at};
}

/// The line that begins at `from`, without its end. `next` becomes the start of the one after it.
std::string_view LineAt(std::string_view text, size_t from, size_t& next) {
    const size_t end = std::min(text.find('\n', from), text.size());
    next = std::min(end + 1, text.size());
    std::string_view line = text.substr(from, end - from);
    if (line.ends_with('\r')) line.remove_suffix(1);
    return line;
}

size_t MarkOf(std::string_view text) { return text.starts_with(kMark) ? kMark.size() : 0; }

} // namespace

TextFinder::TextFinder(const TextQuery& query) : m_query(query), m_text(query.text) {
    if (query.isRegex) m_regex = std::regex(query.text, std::regex::ECMAScript | std::regex::optimize | (query.matchesCase ? std::regex::flag_type() : std::regex::icase));
    if (!query.matchesCase) std::ranges::transform(m_text, m_text.begin(), Lower);
}

std::vector<std::pair<size_t, size_t>> TextFinder::Find(std::string_view line) const {
    std::vector<std::pair<size_t, size_t>> places;
    if (m_query.isRegex) {
        size_t after = 0;
        for (LineMatches match(line.begin(), line.end(), m_regex, kNotEmpty); match != LineMatches(); ++match) {
            const size_t at = static_cast<size_t>((*match)[0].first - line.begin());
            size_t end = static_cast<size_t>((*match)[0].second - line.begin());
            while (IsInsideLetter(line, end)) ++end; // a regular expression counts bytes, and a letter can have more than one
            if (at >= after && end > at) places.emplace_back(at, end - at), after = end;
        }
        return places;
    }
    for (size_t from = 0; !m_text.empty();) {
        const auto start = line.begin() + static_cast<std::ptrdiff_t>(from);
        const auto at = m_query.matchesCase ? std::search(start, line.end(), m_text.begin(), m_text.end()) : std::search(start, line.end(), m_text.begin(), m_text.end(), [](char a, char b) { return Lower(a) == b; });
        if (at == line.end()) break;
        from = static_cast<size_t>(at - line.begin());
        const size_t end = from + m_text.size();
        const bool counts = !m_query.wholeWord || ((from == 0 || !IsWord(line[from - 1])) && (end == line.size() || !IsWord(line[end])));
        if (counts) places.emplace_back(from, m_text.size());
        from = counts ? end : from + 1;
    }
    return places;
}

std::string TextFinder::NewText(std::string_view line, size_t at, size_t size, const std::string& with) const {
    if (!m_query.isRegex) return with;
    for (LineMatches match(line.begin(), line.end(), m_regex, kNotEmpty); match != LineMatches(); ++match)
        if ((*match)[0].first - line.begin() == static_cast<std::ptrdiff_t>(at)) return match->format(with);
    return std::string(line.substr(at, size));
}

std::vector<TextMatch> MatchesOf(const TextFinder& finder, std::string_view text, size_t room) {
    std::vector<TextMatch> matches;
    int number = 0;
    for (size_t from = MarkOf(text); from < text.size() && matches.size() < room;) {
        const std::string_view line = LineAt(text, from, from);
        ++number;
        if (line.size() > kLongestLine * 25) continue; // a file that a program made, and not a person
        const std::vector<std::pair<size_t, size_t>> places = finder.Find(line);
        if (places.empty()) continue;
        const auto whole = std::make_shared<const std::string>(line);
        for (const auto& [at, size] : places)
            if (matches.size() < room) matches.push_back(ShownPart(number, whole, at, size));
    }
    return matches;
}

std::string SearchedText(const std::filesystem::path& file) {
    std::error_code problem;
    if (std::filesystem::file_size(file, problem) > kLargestFile || problem) return "";
    std::string text = ReadFile(file);
    return IsText(text) ? text : "";
}

ReplacedText ReplaceMatches(const TextFinder& finder, std::string_view text, const std::vector<TextMatch>& matches, const std::string& with) {
    ReplacedText done;
    done.text = text.substr(0, MarkOf(text));
    int number = 0;
    auto match = matches.begin();
    for (size_t from = MarkOf(text), next = 0; from < text.size(); from = next) {
        const std::string_view line = LineAt(text, from, next);
        ++number;
        size_t copied = 0;
        for (; match != matches.end() && match->line == number; ++match) {
            if (*match->whole != line || match->at < copied) {
                ++done.missed;
                continue;
            }
            done.text.append(line.substr(copied, match->at - copied)).append(finder.NewText(line, match->at, match->size, with));
            copied = match->at + match->size;
            ++done.count;
        }
        done.text.append(text.substr(from + copied, next - from - copied)); // with the end of the line as it is
    }
    done.missed += static_cast<size_t>(matches.end() - match);
    return done;
}

SearchResults SearchFiles(const std::filesystem::path& folder, const std::vector<std::string>& files, const std::map<std::string, std::string>& unsaved, const TextQuery& query, const std::atomic<int>& newest, int number) {
    SearchResults results;
    try {
        const TextFinder finder(query);
        for (const std::string& path : files) {
            if (newest != number) return results; // the person typed something else
            const auto open = unsaved.find(path);
            FileMatches found{path, MatchesOf(finder, open != unsaved.end() ? open->second : SearchedText(folder / PathFrom(path)), kMostMatches - results.count)};
            if (found.matches.empty()) continue;
            results.count += found.matches.size();
            results.files.push_back(std::move(found));
            if ((results.isCut = results.count >= kMostMatches)) break;
        }
    } catch (const std::regex_error&) {
        results.problem = "This is not a valid regular expression";
    }
    return results;
}

} // namespace next
