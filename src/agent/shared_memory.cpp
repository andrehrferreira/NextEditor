#include "agent/shared_memory.h"
#include "agent/claude_link.h"
#include "agent/transcripts.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kPlace = "claude-memory";
constexpr const char* kNotes = "notes";
/// What each account gave already, so that a note that Claude took away does not come back.
constexpr const char* kTaken = "taken.json";
constexpr const char* kIndex = "MEMORY.md";
constexpr const char* kSecondPage = "more-of-the-index.md";
/// Claude Code loads 200 lines or 25 KB of the index. The rest of that room is for what Claude adds.
constexpr size_t kMostLines = 180;
constexpr size_t kMostBytes = 22'000;
/// Milliseconds that a start waits for another window that copies the same notes.
constexpr unsigned long kTurn = 2000;

std::string Trimmed(std::string text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text;
}

std::set<std::string> TextsOf(const Json& list) {
    std::set<std::string> texts;
    for (const Json& each : list)
        if (each.is_string()) texts.insert(each.get<std::string>());
    return texts;
}

std::vector<std::string> LinesOf(const std::string& text) {
    std::vector<std::string> lines;
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        lines.push_back(Trimmed(text.substr(at, end - at)));
        at = end + 1;
    }
    return lines;
}

std::string Joined(const std::vector<std::string>& lines) {
    std::string text;
    for (const std::string& line : lines) text += line + "\n";
    return text;
}

/// The line, with the new name of a note that had to get one.
std::string Renamed(std::string line, const std::string& old, const std::string& now) {
    const auto isPart = [](char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || std::string_view("_-./").contains(letter); };
    for (size_t at = line.find(old); at != std::string::npos; at = line.find(old, at)) {
        const size_t end = at + old.size();
        const bool isHere = at >= 2 && line.compare(at - 2, 2, "./") == 0 && (at == 2 || line[at - 3] != '.'); // ./name, and not ../name
        const bool isWhole = (at == 0 || !isPart(line[at - 1]) || isHere) && (end == line.size() || !isPart(line[end]) || line[end] == '.');
        if (isWhole) line.replace(at, old.size(), now);
        at += isWhole ? now.size() : old.size();
    }
    return line;
}

/// Puts the new lines where the other index has them: after the line before them that both have, such as a heading, or at the end.
/// What has no room stays in `left`.
std::string Merged(const std::string& index, const std::vector<std::string>& more, std::vector<std::string>& left) {
    const bool isFirst = index.empty();
    std::vector<std::string> lines = LinesOf(index);
    size_t place = lines.size(), bytes = index.size();
    for (const std::string& line : more) {
        if (line.empty() && !isFirst) continue;
        const auto found = isFirst ? lines.end() : std::ranges::find(lines, line);
        if (found != lines.end()) {
            place = static_cast<size_t>(found - lines.begin()) + 1;
        } else if (lines.size() >= kMostLines || bytes + line.size() >= kMostBytes) {
            if (!line.empty()) left.push_back(line);
        } else {
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(place++), line);
            bytes += line.size() + 1;
        }
    }
    return Joined(lines);
}

/// Puts lines into the second page of the index, and names it in the index.
std::string KeepLeft(const fs::path& notes, const std::vector<std::string>& left, std::string& index) {
    std::vector<std::string> lines = LinesOf(ReadFile(notes / kSecondPage));
    if (lines.empty()) lines.emplace_back("# Lines of the index that had no room in MEMORY.md");
    for (const std::string& line : left)
        if (!std::ranges::contains(lines, line)) lines.push_back(line);
    if (!index.contains(kSecondPage)) index += std::string("- [More of this index](") + kSecondPage + "): notes that had no room here\n";
    return WriteWhole(notes / kSecondPage, Joined(lines));
}

/// Copies a note with its time, which tells Claude Code how old it is. False when there is one of this name, or it did not work.
bool CopyNew(const fs::path& from, const fs::path& to, const fs::path& unfinished) {
    std::error_code problem;
    fs::create_directories(to.parent_path(), problem);
#ifdef _WIN32
    return CopyFileW(from.c_str(), unfinished.c_str(), FALSE) && MoveFileExW(unfinished.c_str(), to.c_str(), 0);
#else
    std::error_code ec;
    fs::copy_file(from, unfinished, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    fs::rename(unfinished, to, ec);
    return !ec;
#endif
}

/// Name of the second of two different notes: "testing.md" of the account Studio is "testing.Studio.md".
fs::path NameFor(const fs::path& note, const std::string& owner, int number) {
    std::string name;
    for (const char letter : owner) name += std::isalnum(static_cast<unsigned char>(letter)) || static_cast<unsigned char>(letter) >= 0x80 ? letter : '-';
    return note.parent_path() / PathFrom(PathText(note.stem()) + "." + name + (number > 1 ? "-" + std::to_string(number) : "") + PathText(note.extension()));
}

/// Brings one note and returns the name that it has there, empty when it did not work.
std::string Bring(const fs::path& from, const fs::path& notes, const fs::path& name, const std::string& owner, const fs::path& unfinished, int& taken) {
    constexpr int kMostNames = 100;
    std::error_code problem;
    const std::string text = ReadFile(from);
    if (text.empty() && fs::file_size(from, problem) != 0) return ""; // it could not be read
    fs::path place = name;
    for (int number = 1; number < kMostNames; place = NameFor(name, owner, number++)) {
        if (fs::exists(notes / place, problem)) {
            if (ReadFile(notes / place) == text) return PathText(place);
        } else if (CopyNew(from, notes / place, unfinished)) {
            return ++taken, PathText(place);
        } else {
            return "";
        }
    }
    return "";
}

/// Brings what this account did not give yet, and writes down in `gave` what it gave.
void Take(const NotesOwner& owner, const fs::path& old, const fs::path& notes, const fs::path& unfinished, Json& gave, SharedNotes& shared) {
    std::set<std::string> files = TextsOf(PartOf(gave, "files")), lines = TextsOf(PartOf(gave, "lines"));
    std::vector<std::pair<std::string, std::string>> renamed;
    std::vector<std::string> missing;
    std::error_code problem;
    for (fs::recursive_directory_iterator each(old, problem), end; !problem && each != end; each.increment(problem)) {
        std::error_code missed;
        const fs::path name = each->path().lexically_relative(old);
        const std::string text = PathText(name);
        if (PathText(name.filename()).starts_with('.')) { // locks and the like of Claude Code
            if (each->is_directory(missed)) each.disable_recursion_pending();
            continue;
        }
        if (!each->is_regular_file(missed) || text == kIndex || files.contains(text)) continue;
        const std::string there = Bring(each->path(), notes, name, owner.name, unfinished, shared.taken);
        if (there.empty()) {
            shared.problem = "A note of " + owner.name + " could not be copied: " + text;
            missing.push_back(text); // the next start tries again
            continue;
        }
        files.insert(text);
        if (there != text) renamed.emplace_back(text, there);
    }
    // After the notes, so that the index names none that is not there.
    std::vector<std::string> more;
    for (const std::string& line : LinesOf(ReadFile(old / kIndex))) {
        if (!line.empty() && lines.contains(line) && !line.starts_with('#')) continue; // a heading only says where the next ones go
        if (std::ranges::any_of(missing, [&](const std::string& note) { return line.contains(note); })) continue;
        std::string now = line;
        for (const auto& [was, is] : renamed) now = Renamed(std::move(now), was, is);
        more.push_back(std::move(now));
        lines.insert(line);
    }
    const std::string index = ReadFile(notes / kIndex);
    if (index.empty() && fs::exists(notes / kIndex, problem) && fs::file_size(notes / kIndex, problem) != 0) return void(shared.problem = "The index of the notes could not be read"); // Claude writes it now
    std::vector<std::string> left;
    std::string whole = Merged(index, more, left), why;
    if (!left.empty()) why = KeepLeft(notes, left, whole);
    if (why.empty() && LinesOf(whole) != LinesOf(index)) why = WriteWhole(notes / kIndex, whole);
    if (!why.empty()) return void(shared.problem = "The index of the notes: " + why);
    gave = {{"files", files}, {"lines", lines}};
}

} // namespace

fs::path NotesProject(const fs::path& folder) {
    std::error_code problem;
    fs::path place = fs::canonical(folder, problem);
    if (problem) return folder;
    for (fs::path each = place;; each = each.parent_path()) {
        const fs::path git = each / ".git";
        if (fs::is_directory(git, problem)) return each;
        if (fs::is_regular_file(git, problem)) {
            constexpr std::string_view kStart = "gitdir: ";
            const std::string text = Trimmed(ReadFile(git));
            const fs::path own = text.starts_with(kStart) ? (each / PathFrom(text.substr(kStart.size()))).lexically_normal() : fs::path(), all = own.parent_path().parent_path();
            // The repository has to know this worktree too, or any folder could ask for the notes of another project.
            const bool isKnown = own.parent_path().filename() == "worktrees" && all.filename() == ".git" && fs::equivalent(PathFrom(Trimmed(ReadFile(own / "gitdir"))), git, problem);
            return isKnown ? all.parent_path() : each;
        }
        if (each == each.parent_path()) return place;
    }
}

bool HasOwnNotes(const fs::path& account, const fs::path& folder) {
    const auto isSet = [](const fs::path& file) { return !TextOf(Json::parse(ReadFile(file), nullptr, false), "autoMemoryDirectory").empty(); };
    return (!account.empty() && isSet(account / "settings.json")) || isSet(folder / ".claude/settings.json") || isSet(folder / ".claude/settings.local.json");
}

SharedNotes ShareNotes(const fs::path& store, const std::vector<NotesOwner>& owners, const fs::path& folder) {
    SharedNotes shared;
    const std::string name = ProjectName(NotesProject(folder));
    const fs::path place = LongPath(store / kPlace / PathFrom(name)), notes = place / kNotes, list = place / kTaken;
    std::error_code problem;
    fs::create_directories(notes, problem);
    if (problem) return shared.problem = problem.message(), shared;
    shared.folder = store / kPlace / PathFrom(name) / kNotes;
    const FileTurn turn(list, kTurn);
    if (!turn.IsMine()) return shared; // another window is at it, and what it brings comes to this folder
    Json taken = Json::parse(ReadFile(list), nullptr, false);
    if (!taken.is_object()) taken = Json::object();
    const Json before = taken;
    for (const NotesOwner& owner : owners) {
        const fs::path old = LongPath(owner.folder / "projects" / PathFrom(name) / "memory");
        if (owner.folder.empty() || !fs::is_directory(old, problem)) continue;
        Take(owner, old, notes, place / "coming.new", taken[PathText(owner.folder)], shared);
    }
    if (taken != before)
        if (const std::string why = WriteWhole(list, JsonText(taken)); !why.empty()) shared.problem = "What came along was not written down: " + why;
    return shared;
}

} // namespace next
