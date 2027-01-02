#include "rulebook/lessons.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include <algorithm>
#include <charconv>
#include <string_view>
#include <tuple>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstdlib>
#include <strings.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

std::string_view Trimmed(std::string_view text) {
    const size_t from = text.find_first_not_of(" \t\r\n");
    return from == std::string_view::npos ? std::string_view() : text.substr(from, text.find_last_not_of(" \t\r\n") - from + 1);
}

std::string TextIn(const Json& json, const char* name) {
    const auto found = json.find(name);
    return found != json.end() && found->is_string() ? found->get<std::string>() : "";
}

bool FlagIn(const Json& json, const char* name) {
    const auto found = json.find(name);
    return found != json.end() && (found->is_boolean() ? found->get<bool>() : *found == "true");
}

int NumberIn(const Json& json, const char* name, int standard) {
    const auto found = json.find(name);
    if (found == json.end()) return standard;
    if (found->is_number()) return found->get<int>();
    const std::string text = TextIn(json, name);
    int number = standard;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return number;
}

/// One text or a list of them.
void AddTexts(std::vector<std::string>& texts, const Json& json, const char* name) {
    const auto found = json.find(name);
    if (found == json.end()) return;
    for (const Json& each : found->is_array() ? *found : Json::array({*found}))
        if (each.is_string() && std::ranges::find(texts, each.get<std::string>()) == texts.end()) texts.push_back(each.get<std::string>());
}

/// The first title of a page, or the name of its file.
std::string TitleOf(const std::string& text, const fs::path& file) {
    for (size_t from = 0; from < text.size();) {
        const size_t end = std::min(text.find('\n', from), text.size());
        const std::string_view line(text.data() + from, end - from);
        if (line.starts_with("# ")) return std::string(Trimmed(line.substr(2)));
        from = end + 1;
    }
    return PathText(file.stem());
}

/// The head of a lesson: an object in the first comment, or lines "name: value" between two "---".
Json HeadOf(std::string_view text) {
    text = Trimmed(text);
    if (text.starts_with("<!--")) {
        const std::string_view comment = text.substr(0, text.find("-->"));
        const size_t from = comment.find('{'), to = comment.rfind('}');
        const Json head = from < to && to != std::string_view::npos ? Json::parse(comment.substr(from, to - from + 1), nullptr, false) : Json();
        return head.is_object() ? head : Json::object();
    }
    Json head = Json::object();
    if (!text.starts_with("---")) return head;
    for (size_t from = text.find('\n'); from != std::string_view::npos;) {
        const size_t end = text.find('\n', from + 1);
        const std::string_view line = Trimmed(text.substr(from, end == std::string_view::npos ? end : end - from));
        if (line == "---") return head;
        if (const size_t colon = line.find(':'); colon != std::string_view::npos) {
            std::string_view value = Trimmed(line.substr(colon + 1));
            const auto bare = [](std::string_view item) {
                item = Trimmed(item);
                const bool isQuoted = item.size() > 1 && (item.front() == '"' || item.front() == '\'') && item.front() == item.back();
                return std::string(isQuoted ? item.substr(1, item.size() - 2) : item);
            };
            Json& field = head[std::string(Trimmed(line.substr(0, colon)))];
            if (value.starts_with('[') && value.ends_with(']')) {
                field = Json::array();
                value = value.substr(1, value.size() - 2);
                for (size_t start = 0; start <= value.size();) {
                    const size_t comma = std::min(value.find(',', start), value.size());
                    if (std::string item = bare(value.substr(start, comma - start)); !item.empty()) field.push_back(std::move(item));
                    start = comma + 1;
                }
            } else field = bare(value);
        }
        from = end;
    }
    return Json::object();
}

std::vector<fs::path> FilesIn(const fs::path& folder, std::string_view ending) {
    std::vector<fs::path> files;
    std::error_code problem;
    for (fs::directory_iterator each(folder, problem), end; !problem && each != end; each.increment(problem))
        if (PathText(each->path().filename()).ends_with(ending)) files.push_back(each->path());
    return files;
}

/// A lesson of the rulebook, whose text lies beside its head.
Lesson FromRulebook(const Json& head, const std::string& path) {
    Lesson lesson;
    lesson.title = TextIn(head, "title"), lesson.path = path;
    if (FlagIn(head, "reference")) lesson.kind = Lesson::Kind::Reference;
    AddTexts(lesson.subjects, head, "technique");
    if (lesson.subjects.empty()) AddTexts(lesson.subjects, head, "tags");
    lesson.seen = NumberIn(head, "occurrences", 1);
    lesson.isRetired = !TextIn(head, "retired").empty();
    lesson.cameBack = !lesson.isRetired && head.contains("taughtAt") && lesson.seen > NumberIn(head, "taughtAt", 0);
    lesson.isProven = FlagIn(head, "proven");
    lesson.isPromoted = head.contains("promotedTo");
    lesson.date = TextIn(head, "lastSeenAt");
    return lesson;
}

/// A lesson that the project keeps in a folder of its own.
Lesson FromProject(const fs::path& file, const std::string& path) {
    const std::string text = ReadFile(file);
    const Json head = HeadOf(text);
    Lesson lesson;
    lesson.title = TitleOf(text, file), lesson.path = path;
    AddTexts(lesson.subjects, head, "technique");
    AddTexts(lesson.subjects, head, "stages");
    if (lesson.subjects.empty()) lesson.subjects.push_back(PathText(file.stem()).substr(0, PathText(file.stem()).find('-')));
    lesson.seen = std::max(1, NumberIn(head, "recurrences", 1));
    lesson.isProven = TextIn(head, "fix") == "validated" || FlagIn(head, "proven");
    const std::string status = TextIn(head, "status");
    lesson.isRetired = status == "superseded" || status == "retired";
    lesson.date = TextIn(head, "date");
    return lesson;
}

} // namespace

std::vector<Lesson> ReadLessons(const fs::path& folder) {
    std::vector<Lesson> lessons;
    const auto relative = [&](const fs::path& file) { return PathText(file.lexically_relative(folder)); };
    for (const fs::path& file : FilesIn(folder / ".rulebook/learnings", ".metadata.json")) {
        const Json head = Json::parse(ReadFile(file), nullptr, false);
        if (!head.is_object()) continue;
        std::string path = relative(file);
        path.replace(path.size() - std::string_view(".metadata.json").size(), std::string::npos, ".md");
        lessons.push_back(FromRulebook(head, path));
    }
    const Json config = Json::parse(ReadFile(folder / ".rulebook/rulebook.json"), nullptr, false);
    std::vector<std::string> own;
    if (config.is_object() && config.contains("learning") && config["learning"].is_object()) AddTexts(own, config["learning"], "lessons");
    for (const std::string& each : own)
        for (const fs::path& file : FilesIn(folder / PathFrom(each), ".md"))
#ifdef _WIN32
            if (const std::string name = PathText(file.filename()); _stricmp(name.c_str(), "readme.md") != 0 && _stricmp(name.c_str(), "index.md") != 0) lessons.push_back(FromProject(file, relative(file)));
#else
            if (const std::string name = PathText(file.filename()); ::strcasecmp(name.c_str(), "readme.md") != 0 && ::strcasecmp(name.c_str(), "index.md") != 0) lessons.push_back(FromProject(file, relative(file)));
#endif

    const auto remember = [&](const fs::path& file, const std::string& path, const char* subject) {
        Lesson page;
        page.kind = Lesson::Kind::Memory, page.title = TitleOf(ReadFile(file), file), page.path = path, page.subjects = {subject};
        lessons.push_back(std::move(page));
    };
    constexpr std::pair<const char*, const char*> kMemory[] = {{".rulebook/knowledge/patterns", "Pattern"}, {".rulebook/knowledge/anti-patterns", "Anti-pattern"}, {".rulebook/decisions", "Decision"}};
    for (const auto& [place, subject] : kMemory)
        for (const fs::path& file : FilesIn(folder / place, ".md")) remember(file, relative(file), subject);
    std::error_code problem;
#ifdef _WIN32
    wchar_t home[MAX_PATH] = {};
    if (const DWORD size = GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH); size && size < MAX_PATH)
        if (const fs::path rules = fs::path(home) / ".claude/operator.md"; fs::exists(rules, problem)) remember(rules, PathText(rules), "Your rules, in every project");
#else
    if (const char* home = std::getenv("HOME"); home && *home)
        if (const fs::path rules = fs::path(home) / ".claude/operator.md"; fs::exists(rules, problem)) remember(rules, PathText(rules), "Your rules, in every project");
#endif

    std::ranges::stable_sort(lessons, [](const Lesson& a, const Lesson& b) { return std::tie(a.isRetired, b.cameBack, b.seen, b.date) < std::tie(b.isRetired, a.cameBack, a.seen, a.date); });
    return lessons;
}

} // namespace next
