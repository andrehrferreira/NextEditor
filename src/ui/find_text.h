#pragma once
#include <atomic>
#include <filesystem>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// What the person looks for in the files of the folder.
struct TextQuery {
    bool operator==(const TextQuery&) const = default;

    std::string text;
    bool matchesCase = false;
    bool wholeWord = false;
    bool isRegex = false;
};

/// One place where the text is.
struct TextMatch {
    /// Counts from 1.
    int line = 0;
    /// The line without its spaces at the start, or from near the match when it is long, and where the text is in it.
    std::string text;
    size_t from = 0;
    size_t size = 0;
    /// The line as it is in the file, without its end, and where the text is in it. The matches of one line share it.
    std::shared_ptr<const std::string> whole;
    size_t at = 0;
};

struct FileMatches {
    std::string path;
    std::vector<TextMatch> matches;
};

/// Finds the matches of a line. Throws std::regex_error for a regular expression that is not valid.
class TextFinder {
public:
    explicit TextFinder(const TextQuery& query);
    /// All of them, as their start and size.
    std::vector<std::pair<size_t, size_t>> Find(std::string_view line) const;
    /// What takes the place of a match that Find gave. In `with`, $1 and $& count for a regular expression alone.
    std::string NewText(std::string_view line, size_t at, size_t size, const std::string& with) const;

private:
    TextQuery m_query;
    std::string m_text;
    std::regex m_regex;
};

/// Matches that a search lists at most.
inline constexpr size_t kMostMatches = 5000;

/// The matches of a text, no more than `room`.
std::vector<TextMatch> MatchesOf(const TextFinder& finder, std::string_view text, size_t room);
/// Text of a file for the search. Empty for one that is too large or is not text.
std::string SearchedText(const std::filesystem::path& file);

struct ReplacedText {
    std::string text;
    size_t count = 0;
    /// Matches that are not there any more as they were found.
    size_t missed = 0;
};
/// Puts `with` in the place of the matches, which are in the order of the text. All the other bytes stay.
ReplacedText ReplaceMatches(const TextFinder& finder, std::string_view text, const std::vector<TextMatch>& matches, const std::string& with);

struct SearchResults {
    std::vector<FileMatches> files;
    size_t count = 0;
    /// There are more than the list has.
    bool isCut = false;
    std::string problem;
};
/// Looks in all the files. `unsaved` has the texts that are not as on the disk, by path. Stops when `newest` is not `number` any more.
SearchResults SearchFiles(const std::filesystem::path& folder, const std::vector<std::string>& files, const std::map<std::string, std::string>& unsaved, const TextQuery& query, const std::atomic<int>& newest, int number);

} // namespace next
