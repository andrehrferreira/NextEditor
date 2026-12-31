#include "agent/afresh.h"
#include "agent/claude_link.h"
#include "agent/relay.h"
#include "platform/files.h"
#include "platform/programs.h"
#include <algorithm>
#include <format>
#include <ranges>
#include <string_view>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

constexpr std::string_view kEndOfName = ".todo.json";
constexpr size_t kLongestWords = 300, kLongestAnswer = 700, kLongestName = 80;
constexpr size_t kLastWords = 3, kMostSteps = 8, kMostFiles = 10;

/// In one line, without the tags of a frame, and not longer than this.
std::string Short(const std::string& text, size_t longest) {
    std::string line = OneLine(WithoutFrames(text));
    if (line.size() <= longest) return line;
    size_t end = longest;
    while (end > 0 && (static_cast<unsigned char>(line[end]) & 0xc0) == 0x80) --end; // not in the middle of a letter
    return line.substr(0, end) + "...";
}

/// From the folder of the project where it is inside of it, which is shorter.
std::string PlaceText(const std::filesystem::path& file, const std::filesystem::path& folder) {
    const std::filesystem::path inside = file.lexically_relative(folder);
    return PathText(inside.empty() || *inside.begin() == ".." ? file : inside);
}

/// The last files that a tool read or changed, the newest first.
std::vector<std::string> FilesOf(const Timeline& timeline, const std::filesystem::path& folder) {
    std::vector<std::string> files;
    for (const ChatEntry& entry : timeline.Entries() | std::views::reverse) {
        if (entry.kind != Kind::Tool || files.size() == kMostFiles) continue;
        const std::string file = TextOf(entry.tool.input, "file_path");
        if (file.empty()) continue;
        std::string place = Short(PlaceText(PathFrom(file).lexically_normal(), folder), kLongestName);
        if (!std::ranges::contains(files, place)) files.push_back(std::move(place));
    }
    return files;
}

} // namespace

Journal JournalOf(const std::filesystem::path& folder, const std::vector<std::string>& sessions) {
    for (const std::string& session : sessions) {
        if (session.empty()) continue;
        for (std::filesystem::path place = folder;; place = place.parent_path()) {
            const std::filesystem::path file = place / ".rulebook/sessions" / PathFrom(session + std::string(kEndOfName));
            std::error_code problem;
            if (std::filesystem::is_regular_file(file, problem)) {
                const Json journal = Json::parse(ReadFile(file), nullptr, false);
                return {file, PartOf(journal, "open").empty() && !PartOf(journal, "done").empty()};
            }
            if (place == place.parent_path()) break;
        }
    }
    return {};
}

int64_t LastWordAt(const Timeline& timeline) {
    const auto isWord = [](const ChatEntry& entry) { return entry.kind != Kind::Notice && entry.kind != Kind::Problem && entry.kind != Kind::Local; };
    const auto last = std::ranges::find_if(timeline.Entries() | std::views::reverse, isWord);
    return last == timeline.Entries().rend() ? 0 : last->time;
}

std::string AfreshText(const Timeline& timeline, const std::filesystem::path& folder, const std::filesystem::path& journal, const std::filesystem::path& record) {
    std::string place = PathText(record);
    if (place.starts_with("//?/")) place.erase(0, 4); // the mark of the long paths, which not every program takes
    const std::string all = place.empty() ? "" : std::format("All of it is in {}: search there only if something is missing.", place);
    if (!journal.empty()) {
        const std::string name = PathText(journal.filename());
        return std::format("This goes on from an earlier conversation. What is open is in {}, and the lines with \"e\":\"keep\" in {}.jsonl beside it are the decisions: read these first. ", PlaceText(journal, folder),
                           name.substr(0, name.size() - kEndOfName.size())) + all;
    }
    std::vector<std::string> said, steps;
    std::string answer;
    for (const ChatEntry& entry : timeline.Entries()) {
        if (entry.kind == Kind::Person && !entry.text.empty() && !entry.text.starts_with('/')) said.push_back(Short(entry.text, kLongestWords));
        if (entry.kind == Kind::Text && !entry.text.empty()) answer = entry.text;
    }
    for (const TodoStep& step : timeline.Todos())
        if (step.state != TodoStep::State::Done && steps.size() < kMostSteps) steps.push_back(Short(step.text, kLongestName));
    std::string text = "This goes on from an earlier conversation. What it was about, in short:\n";
    const auto list = [&](std::string_view title, const std::vector<std::string>& lines) {
        if (lines.empty()) return;
        text += std::string(title) + "\n";
        for (const std::string& line : lines) text += "- " + line + "\n";
    };
    if (!said.empty()) list("I asked first:", {said.front()});
    if (said.size() > 1) list("I said last:", {said.end() - static_cast<std::ptrdiff_t>(std::min(kLastWords, said.size() - 1)), said.end()});
    list("Steps still open:", steps);
    list("Files, the newest first:", FilesOf(timeline, folder));
    if (!answer.empty()) list("The last answer was:", {Short(answer, kLongestAnswer)});
    return text + all;
}

} // namespace next
