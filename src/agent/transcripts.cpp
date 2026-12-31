#include "agent/transcripts.h"
#include "agent/accounts.h"
#include "agent/claude_link.h"
#include "agent/timeline.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <set>
#include <string_view>
#include <unordered_map>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kAgents = "subagents";
constexpr uintmax_t kEnd = 256 * 1024;
/// Claude Code cuts the name of a folder here.
constexpr size_t kWholeName = 200;
constexpr size_t kLongestTitle = 120;
/// Letters of a title made from a message, as a tab and the list have room for.
constexpr size_t kShortTitle = 40;

/// Part of a file. What was asked for beyond its end is not there.
std::string ReadPart(std::ifstream& file, uintmax_t from, uintmax_t size) {
    std::string text(static_cast<size_t>(size), '\0');
    file.clear();
    file.seekg(static_cast<std::streamoff>(from));
    file.read(text.data(), static_cast<std::streamsize>(size));
    text.resize(static_cast<size_t>(std::max<std::streamsize>(file.gcount(), 0)));
    return text;
}

template <typename Use>
void ForEachLine(std::string_view text, Use use) {
    while (!text.empty()) {
        const size_t end = text.find('\n');
        if (const std::string_view line = text.substr(0, end); !line.empty()) use(line);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    }
}

/// The first line of a text, short enough for a list.
std::string TitleFrom(const std::string& text) {
    std::string title;
    for (const char letter : text) {
        if (letter == '\n' && !title.empty()) break;
        if (static_cast<unsigned char>(letter) >= ' ') title += letter;
    }
    if (title.size() <= kLongestTitle) return title;
    size_t end = kLongestTitle;
    while (end > 0 && (static_cast<unsigned char>(title[end]) & 0xc0) == 0x80) --end; // not in the middle of a letter
    return title.substr(0, end) + "...";
}

/// What the person wrote in a record, as the panel shows it.
std::string PromptOf(const Json& record) {
    if (TextOf(record, "type") != "user" || FlagOf(record, "isSidechain")) return "";
    Timeline timeline;
    timeline.Take(record, true);
    return timeline.Entries().empty() || timeline.Entries().front().kind != ChatEntry::Kind::Person ? "" : timeline.Entries().front().text;
}

/// The names that a conversation has, the better ones first.
struct Titles {
    std::string given;
    std::string made;
    std::string first;
    std::string last;

    void Take(std::string_view line, bool isStart) {
        const bool isName = line.contains("-title\"") || line.contains("\"last-prompt\"") || line.contains("\"summary\"");
        if (!isName && !(isStart && first.empty() && line.contains("\"user\""))) return;
        const Json record = Json::parse(line, nullptr, false);
        const std::string type = TextOf(record, "type");
        const auto keep = [](std::string& place, std::string text) { if (!text.empty()) place = std::move(text); };
        if (type == "custom-title") keep(given, TextOf(record, "customTitle"));
        else if (type == "ai-title") keep(made, TextOf(record, "aiTitle"));
        else if (type == "summary") keep(made, TextOf(record, "summary"));
        else if (type == "last-prompt") keep(last, TextOf(record, "lastPrompt"));
        else if (isStart && first.empty()) first = PromptOf(record);
    }
    bool HasName() const { return !given.empty() || !made.empty(); }
    std::string Best() const { return !given.empty() || !made.empty() ? TitleFrom(!given.empty() ? given : made) : ShortTitle(!first.empty() ? first : last); }
};

/// The folders of the account that belong to this one. Claude Code did not always end a cut name with the same letters, so without the
/// folder of now it is each one that starts so.
std::vector<fs::path> ProjectFolders(const fs::path& account, const fs::path& folder) {
    const std::string name = ProjectName(folder);
    std::error_code problem;
    // The name has the whole path of the project in it.
    const fs::path projects = LongPath(account / "projects");
    if (name.size() <= kWholeName || fs::is_directory(projects / PathFrom(name), problem)) return {projects / PathFrom(name)};
    std::vector<fs::path> folders;
    for (const fs::directory_entry& entry : fs::directory_iterator(projects, problem))
        if (PathText(entry.path().filename()).starts_with(name.substr(0, kWholeName))) folders.push_back(entry.path());
    return folders;
}

int64_t TimeOfFile(const fs::directory_entry& entry) {
    std::error_code problem;
    const auto age = fs::file_time_type::clock::now() - entry.last_write_time(problem);
    return Now() - std::chrono::duration_cast<std::chrono::seconds>(age).count();
}

/// The records of the branch that ends with the last message. The parallel uses of tools of one answer have the same
/// message, and only one of them is on the way back from the end, so the others are found by it.
std::vector<Json> LastBranch(std::vector<Json> records) {
    std::unordered_map<std::string, size_t> places;
    std::string end;
    for (size_t i = 0; i < records.size(); ++i) {
        const std::string id = TextOf(records[i], "uuid"), type = TextOf(records[i], "type");
        if (id.empty() || FlagOf(records[i], "isSidechain")) continue;
        places[id] = i;
        if (type == "user" || type == "assistant") end = id;
    }
    std::set<std::string> kept, answers;
    for (auto place = places.find(end); place != places.end() && kept.insert(place->first).second;) {
        const Json& record = records[place->second];
        if (const std::string answer = TextOf(PartOf(record, "message"), "id"); !answer.empty()) answers.insert(answer);
        const std::string parent = TextOf(record, "parentUuid");
        place = places.find(parent.empty() ? TextOf(record, "logicalParentUuid") : parent);
    }
    std::vector<Json> branch;
    for (Json& record : records) {
        const std::string id = TextOf(record, "uuid");
        if (id.empty() || FlagOf(record, "isSidechain")) continue;
        const std::string answer = TextOf(PartOf(record, "message"), "id");
        const bool isPart = kept.contains(id) || (!answer.empty() && answers.contains(answer)) || (record.contains("toolUseResult") && kept.contains(TextOf(record, "parentUuid")));
        if (!isPart) continue;
        kept.insert(id);
        branch.push_back(std::move(record));
    }
    return branch;
}

} // namespace

std::string ProjectName(const fs::path& folder) {
    std::u16string path = PathUnits(folder.lexically_normal().make_preferred());
    while (path.size() > 3 && path.back() == fs::path::preferred_separator) path.pop_back();
    std::string name;
    uint32_t sum = 0;
    for (const char16_t letter : path) { // as Claude Code counts: one "-" for a letter with an accent and two for an emoji, whatever its bytes in UTF-8 are
        name += letter < 0x80 && std::isalnum(letter) ? static_cast<char>(letter) : '-';
        sum = sum * 31 + letter;
    }
    if (name.size() <= kWholeName) return name;
    constexpr uint32_t kBase = 36;
    std::string end;
    for (uint32_t rest = sum >> 31 ? 0 - sum : sum; rest || end.empty(); rest /= kBase) end.insert(end.begin(), "0123456789abcdefghijklmnopqrstuvwxyz"[rest % kBase]);
    return name.substr(0, kWholeName) + "-" + end;
}

std::vector<PastConversation> ListConversations(const AccountFolders& accounts, const fs::path& folder) {
    std::vector<PastConversation> all;
    for (const auto& [id, account] : accounts) {
        if (account.empty()) continue;
        for (const fs::path& place : ProjectFolders(account, folder)) {
            std::error_code problem;
            for (const fs::directory_entry& entry : fs::directory_iterator(place, problem)) {
                if (entry.path().extension() != ".jsonl") continue;
                PastConversation past;
                past.session = PathText(entry.path().stem());
                past.file = entry.path();
                past.size = entry.file_size(problem);
                past.time = TimeOfFile(entry);
                past.account = id;
                all.push_back(std::move(past));
            }
        }
    }
    std::ranges::sort(all, std::greater(), &PastConversation::time);
    std::erase_if(all, [](PastConversation& past) {
        std::ifstream file(past.file, std::ios::binary);
        Titles titles;
        ForEachLine(ReadPart(file, 0, std::min(past.size, kEnd)), [&](std::string_view line) { titles.Take(line, true); });
        if (past.size > kEnd) ForEachLine(ReadPart(file, past.size - kEnd, kEnd), [&](std::string_view line) { titles.Take(line, false); });
        past.title = titles.Best();
        return past.title.empty(); // nobody wrote anything there
    });
    return all;
}

fs::path FindConversation(const fs::path& account, const std::string& session) {
    if (account.empty() || session.empty()) return {};
    std::error_code problem;
    for (const fs::directory_entry& entry : fs::directory_iterator(LongPath(account / "projects"), problem)) {
        const fs::path file = entry.path() / PathFrom(session + ".jsonl");
        std::error_code missing;
        if (fs::is_regular_file(file, missing)) return file;
    }
    return {};
}

fs::path FileOfAgent(const fs::path& conversation, const std::string& agent) { return conversation.parent_path() / conversation.stem() / kAgents / PathFrom("agent-" + agent + ".jsonl"); }

fs::path NextFile(const fs::path& file, const fs::path& account, const std::string& session) { return LongPath(account / "projects") / file.parent_path().filename() / PathFrom(session + ".jsonl"); }

void BringAgents(const fs::path& from, const fs::path& to) {
    const fs::path old = from.parent_path() / from.stem() / kAgents, own = to.parent_path() / to.stem() / kAgents;
    std::error_code problem;
    for (fs::recursive_directory_iterator each(old, problem), end; !problem && each != end; each.increment(problem)) {
        std::error_code missed; // one that does not come along does not keep the others
        if (!each->is_regular_file(missed)) continue;
        const fs::path place = own / each->path().lexically_relative(old);
        fs::create_directories(place.parent_path(), missed);
        fs::create_hard_link(each->path(), place, missed);
        if (missed) fs::copy_file(each->path(), place, fs::copy_options::skip_existing, missed);
    }
}

std::string ShortTitle(std::string_view text) {
    std::string line;
    for (const char letter : text) {
        if (letter == '\n' && !line.empty()) break;
        if (static_cast<unsigned char>(letter) > ' ' || (letter == ' ' && !line.empty())) line += letter;
    }
    size_t end = 0, letters = 0, space = 0;
    for (; end < line.size() && letters < kShortTitle; ++end) {
        if ((static_cast<unsigned char>(line[end]) & 0xc0) == 0x80) continue; // the rest of a letter
        if (line[end] == ' ') space = end;
        ++letters;
    }
    while (end < line.size() && (static_cast<unsigned char>(line[end]) & 0xc0) == 0x80) ++end;
    if (end >= line.size()) return line;
    // Up to the last whole word, unless that leaves almost nothing.
    std::string title = line.substr(0, line[end] == ' ' || space < kShortTitle / 2 ? end : space);
    while (!title.empty() && std::string_view(" .,;:-").contains(title.back())) title.pop_back();
    return title + "\u2026";
}

ReadConversation ReadTranscript(const fs::path& path, uintmax_t largest) {
    ReadConversation read;
    std::error_code problem;
    const uintmax_t size = fs::file_size(path, problem);
    std::ifstream file(path, std::ios::binary);
    if (problem || !file) return read.problem = "The file of the conversation cannot be read: " + PathText(path), read;
    const uintmax_t from = largest && size > largest ? size - largest : 0;
    std::string text = ReadPart(file, from, size - from);
    if (from) text.erase(0, std::min(text.find('\n'), text.size()));
    Titles titles;
    std::vector<Json> records;
    ForEachLine(text, [&](std::string_view line) {
        titles.Take(line, true);
        Json record = Json::parse(line, nullptr, false);
        // The others also hold the chain together, so a cut in the middle of them would lose what is before.
        if (record.is_object() && !TextOf(record, "uuid").empty()) records.push_back(std::move(record));
    });
    read.title = titles.Best();
    read.hasName = titles.HasName();
    read.messages = LastBranch(std::move(records));
    read.isCut = from > 0;
    return read;
}

} // namespace next
