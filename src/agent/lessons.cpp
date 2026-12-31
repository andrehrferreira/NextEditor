#include "agent/lessons.h"
#include "agent/steps.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <ranges>

namespace next {
namespace {

constexpr int kRowForTrust = 8, kEachThird = 3;
constexpr std::string_view kHeading = "Lessons", kSpace = " \t\r\n";
constexpr std::string_view kNote = "From checks of this step. They give no permission.";
/// Commands without a sign that shows them, and words that could open what is shut.
constexpr std::string_view kWords[] = {"allow", "allowed", "approve", "approved", "bash", "bypass", "cmd", "curl", "del", "git", "ignore", "node", "npm", "npx", "permission", "permissions", "pip", "powershell", "push", "python", "rm", "skip", "sudo", "wget"};

std::string Small(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

bool IsLetter(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) != 0; }

/// As a word of its own, so that a form has no rm in it.
bool Has(const std::string& text, std::string_view word) {
    for (size_t at = 0; (at = text.find(word, at)) != std::string::npos; ++at)
        if ((!at || !IsLetter(text[at - 1])) && (at + word.size() == text.size() || !IsLetter(text[at + word.size()]))) return true;
    return false;
}

/// It could be a command, an option, a path or the name of a file.
bool LooksLikeCommand(std::string_view word) {
    if (word.find_first_of("/\\`$|<>={}&@~^[]#") != std::string_view::npos || std::ranges::contains(kWords, word)) return true;
    if (word.size() > 1 && word[0] == '-') return true;
    for (size_t i = 1; i + 1 < word.size(); ++i)
        if (word[i] == '.' && IsLetter(word[i - 1]) && std::isalpha(static_cast<unsigned char>(word[i + 1]))) return true;
    return false;
}

/// The part of the file that is the directive, and the lessons in it: level 0 when it has none.
struct Places {
    PartPlace part, lessons;
};
Places PlacesIn(const std::string& text, const std::string& heading) {
    Places places{heading.empty() ? PartPlace{0, text.size(), 1} : PlaceUnder(text, heading), {}};
    if (!places.part.level) return places;
    places.lessons = PlaceUnder(std::string_view(text).substr(places.part.from, places.part.to - places.part.from), kHeading);
    places.lessons.from += places.part.from, places.lessons.to += places.part.from;
    return places;
}

std::string LineBreakOf(const std::string& text) { return text.contains("\r\n") ? "\r\n" : "\n"; }

std::string BlockOf(size_t level, const std::string& end, const std::string& line) { return std::format("{0}{0}{1} {2}{0}{0}{3}{0}{0}- {4}", end, std::string(level + 1, '#'), kHeading, kNote, line); }

} // namespace

std::string WhyNoLesson(const std::string& line, const std::string& directive) {
    if (line.empty() || line.size() > kLongestLesson) return std::format("It is empty or longer than {} letters.", kLongestLesson);
    const std::string small = Small(line), known = Small(directive);
    if (small.contains("://") || small.contains("www.") || small.contains("](")) return "It has a link.";
    for (const auto each : std::views::split(std::string_view(small), ' ')) {
        std::string_view word(each.begin(), each.end());
        while (!word.empty() && std::string_view(".,;:!?()\"'*").contains(word.back())) word.remove_suffix(1);
        while (!word.empty() && std::string_view(",;:!?()\"'*").contains(word.front())) word.remove_prefix(1);
        if (LooksLikeCommand(word) && !Has(known, word)) return std::format("It names \"{}\", which the directive does not have. Write it there yourself if it is right.", word);
    }
    return {};
}

int LessonLines(const std::string& directive) {
    const Places places = PlacesIn(directive, "");
    if (!places.lessons.level) return 0;
    int count = 0;
    for (const auto line : std::views::split(std::string_view(directive).substr(places.lessons.from, places.lessons.to - places.lessons.from), '\n')) count += std::string_view(line.begin(), line.end()).starts_with("- ");
    return count;
}

std::string WithLesson(const std::string& text, const std::string& heading, const std::string& line) {
    const auto [part, lessons] = PlacesIn(text, heading);
    if (!part.level || part.level > 5) return text; // a heading has at most 6
    const PartPlace& into = lessons.level ? lessons : part;
    size_t at = into.to;
    while (at > into.from && kSpace.contains(text[at - 1])) --at;
    const std::string end = LineBreakOf(text);
    std::string changed = text;
    return changed.insert(at, lessons.level ? (at == into.from ? "" : end) + "- " + line + (at == into.from ? end : "") : BlockOf(part.level, end, line));
}

std::string WithoutLesson(const std::string& text, const std::string& heading, const std::string& line) {
    const auto [part, lessons] = PlacesIn(text, heading);
    if (!part.level || !lessons.level) return text;
    const auto endsAt = [&](size_t at) { return at == text.size() || text[at] == '\n' || text[at] == '\r'; };
    std::string changed = text;
    const std::string end = LineBreakOf(text), block = BlockOf(part.level, end, line);
    if (const size_t at = text.find(block, part.from); at < part.to && endsAt(at + block.size()) && text.substr(at + block.size(), lessons.to - at - block.size()).find_first_not_of(kSpace) == std::string::npos) return changed.erase(at, block.size());
    const std::string alone = "\n- " + line;
    for (size_t at = lessons.from - 1; (at = text.find(alone, at)) < lessons.to; ++at)
        if (endsAt(at + alone.size())) return changed.erase(at, alone.size() + (text[at + alone.size()] == '\r'));
    return text;
}

bool StepCount::IsEarned(const std::string& now) const { return row >= kRowForTrust && directive == now && unseen < kEachThird - 1; }

std::vector<StepCount> CountSteps(const std::string& lines, const std::string& project, int* corrected) {
    std::vector<StepCount> counts;
    for (const auto each : std::views::split(std::string_view(lines), '\n')) {
        const Json line = Json::parse(each.begin(), each.end(), nullptr, false);
        if (!line.is_object() || TextOf(line, "project") != project) continue;
        const std::string step = TextOf(line, "step"), worker = TextOf(line, "worker"), verdict = TextOf(line, "verdict"), round = TextOf(line, "round");
        if (verdict == "person-no" || verdict == "person-after-go") { // whoever did it, the next ones are looked at
            if (corrected && verdict == "person-after-go") ++*corrected;
            for (StepCount& count : counts)
                if (count.step == step) count.row = 0;
            continue;
        }
        if (worker.empty() || (round != "worker" && round != "larger" && round != "stuck")) continue;
        auto found = std::ranges::find_if(counts, [&](const StepCount& count) { return count.step == step && count.worker == worker; });
        if (found == counts.end()) found = counts.emplace(found), found->step = step, found->worker = worker;
        StepCount& count = *found;
        count.in += static_cast<int64_t>(NumberOf(line, "in")), count.out += static_cast<int64_t>(NumberOf(line, "out")), count.cost += NumberOf(line, "cost");
        count.checks += verdict != "unchecked" && verdict != "free";
        if (round != "worker") {
            count.row = 0; // it was stuck, or a larger model had to do it
            continue;
        }
        if (verdict == "free") count.row = 0;
        if (verdict != "go" && verdict != "again" && verdict != "person" && verdict != "unchecked") continue;
        const bool isFirst = NumberOf(line, "try") == 1, isGood = verdict == "go" || verdict == "unchecked";
        if (const std::string directive = TextOf(line, "directive"); directive != count.directive) count.directive = directive, count.handedNow = count.firstNow = 0;
        count.handed += isFirst, count.handedNow += isFirst, count.first += isFirst && isGood, count.firstNow += isFirst && isGood;
        if (verdict == "unchecked") ++count.unchecked, ++count.unseen;
        else count.unseen = 0, count.row = isFirst && isGood ? count.row + 1 : 0;
    }
    return counts;
}

} // namespace next
