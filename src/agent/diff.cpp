#include "agent/diff.h"
#include "agent/claude_link.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <unordered_map>
#include <utility>

namespace next {
namespace {

/// Above it, the table that compares each line with each other would take too much. Such a change is divided at lines that are only
/// once in both texts, and without one it is shown whole.
constexpr size_t kLargestTable = 4'000'000;

/// Lines of the text before and of the one after, each from the first number up to the second one.
struct Part {
    size_t before = 0;
    size_t endBefore = 0;
    size_t after = 0;
    size_t endAfter = 0;
};

/// The lines that are only once in both sides of the part, as many of them as come in the same order in both.
std::vector<std::pair<size_t, size_t>> AnchorsOf(const std::vector<std::string>& before, const std::vector<std::string>& after, const Part& part) {
    struct Seen {
        int timesBefore = 0;
        int timesAfter = 0;
        size_t place = 0;
    };
    std::unordered_map<std::string_view, Seen> seen;
    for (size_t i = part.before; i < part.endBefore; ++i) ++seen[before[i]].timesBefore;
    for (size_t i = part.after; i < part.endAfter; ++i)
        if (const auto found = seen.find(after[i]); found != seen.end()) ++found->second.timesAfter, found->second.place = i;
    struct Pair {
        size_t before = 0;
        size_t after = 0;
        /// The pair that comes before this one in the longest row that ends here.
        size_t previous = 0;
    };
    constexpr size_t kNone = std::numeric_limits<size_t>::max();
    std::vector<Pair> pairs;
    std::vector<size_t> ends; // for each length, the pair that ends such a row the earliest in the text after
    for (size_t i = part.before; i < part.endBefore; ++i) {
        const Seen& line = seen.find(before[i])->second;
        if (line.timesBefore != 1 || line.timesAfter != 1) continue;
        const auto place = std::ranges::lower_bound(ends, line.place, {}, [&](size_t pair) { return pairs[pair].after; });
        pairs.push_back({i, line.place, place == ends.begin() ? kNone : *std::prev(place)});
        if (place == ends.end()) ends.push_back(pairs.size() - 1);
        else *place = pairs.size() - 1;
    }
    std::vector<std::pair<size_t, size_t>> anchors;
    for (size_t pair = ends.empty() ? kNone : ends.back(); pair != kNone; pair = pairs[pair].previous) anchors.emplace_back(pairs[pair].before, pairs[pair].after);
    std::ranges::reverse(anchors);
    return anchors;
}

} // namespace

std::vector<std::string> LinesOf(std::string_view text) {
    std::vector<std::string> lines;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string line(text.substr(0, end));
        if (line.ends_with('\r')) line.pop_back();
        lines.push_back(std::move(line));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    }
    return lines;
}

std::vector<DiffLine> DiffOf(std::string_view beforeText, std::string_view afterText, int firstLine) {
    using Kind = DiffLine::Kind;
    const std::vector<std::string> before = LinesOf(beforeText), after = LinesOf(afterText);
    std::vector<DiffLine> lines;
    const auto add = [&](Kind kind, size_t b, size_t a) {
        lines.push_back({kind, kind == Kind::Added ? 0 : firstLine + static_cast<int>(b), kind == Kind::Removed ? 0 : firstLine + static_cast<int>(a), kind == Kind::Added ? after[a] : before[b]});
    };
    // The parts that are left to compare, the next one at the back.
    std::vector<Part> parts{{0, before.size(), 0, after.size()}};
    while (!parts.empty()) {
        auto [b, endBefore, a, endAfter] = parts.back();
        parts.pop_back();
        for (; b < endBefore && a < endAfter && before[b] == after[a]; ++b, ++a) add(Kind::Same, b, a);
        size_t same = 0;
        while (b < endBefore - same && a < endAfter - same && before[endBefore - same - 1] == after[endAfter - same - 1]) ++same;
        endBefore -= same, endAfter -= same;
        const size_t rows = endBefore - b, columns = endAfter - a;
        if (rows * columns <= kLargestTable) {
            // How many lines the two rests have in common, from each pair of lines on.
            const size_t startBefore = b, startAfter = a;
            std::vector<uint32_t> common((rows + 1) * (columns + 1));
            const auto at = [&](size_t row, size_t column) -> uint32_t& { return common[row * (columns + 1) + column]; };
            for (size_t row = rows; row-- > 0;)
                for (size_t column = columns; column-- > 0;)
                    at(row, column) = before[b + row] == after[a + column] ? at(row + 1, column + 1) + 1 : std::max(at(row + 1, column), at(row, column + 1));
            while (b < endBefore && a < endAfter) {
                const size_t row = b - startBefore, column = a - startAfter;
                if (before[b] == after[a]) add(Kind::Same, b++, a++);
                else if (at(row + 1, column) >= at(row, column + 1)) add(Kind::Removed, b++, a);
                else add(Kind::Added, b, a++);
            }
        } else if (const std::vector<std::pair<size_t, size_t>> anchors = AnchorsOf(before, after, {b, endBefore, a, endAfter}); !anchors.empty()) {
            // Each part goes up to a line that is surely the same, and the next one begins with that line.
            if (same) parts.push_back({endBefore, endBefore + same, endAfter, endAfter + same});
            parts.push_back({anchors.back().first, endBefore, anchors.back().second, endAfter});
            for (size_t i = anchors.size(); i-- > 0;) parts.push_back({i ? anchors[i - 1].first : b, anchors[i].first, i ? anchors[i - 1].second : a, anchors[i].second});
            continue;
        }
        for (; b < endBefore; ++b) add(Kind::Removed, b, a);
        for (; a < endAfter; ++a) add(Kind::Added, b, a);
        for (size_t i = 0; i < same; ++i) add(Kind::Same, endBefore + i, endAfter + i);
    }
    return lines;
}

std::vector<DiffLine> DiffFromPatch(const Json& patch) {
    using Kind = DiffLine::Kind;
    std::vector<DiffLine> lines;
    if (!patch.is_array()) return lines;
    for (const Json& part : patch) {
        if (const std::string title = TextOf(part, "title"); !lines.empty() || !title.empty()) lines.push_back({Kind::Gap, 0, 0, title});
        int before = static_cast<int>(NumberOf(part, "oldStart", 1)), after = static_cast<int>(NumberOf(part, "newStart", 1));
        for (const Json& each : PartOf(part, "lines")) {
            const std::string line = each.is_string() ? each.get<std::string>() : "";
            const char sign = line.empty() ? ' ' : line.front();
            if (sign == '\\') continue; // "No newline at end of file"
            const Kind kind = sign == '+' ? Kind::Added : sign == '-' ? Kind::Removed : Kind::Same;
            lines.push_back({kind, kind == Kind::Added ? 0 : before++, kind == Kind::Removed ? 0 : after++, line.empty() ? "" : line.substr(1)});
            if (lines.back().text.ends_with('\r')) lines.back().text.pop_back();
        }
    }
    return lines;
}

int CountOf(const std::vector<DiffLine>& lines, DiffLine::Kind kind) { return static_cast<int>(std::ranges::count(lines, kind, &DiffLine::kind)); }

} // namespace next
