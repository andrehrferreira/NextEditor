#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Lines in the part "Lessons" of a directive, also those that a person wrote, and the bytes of a directive that a check is shown.
inline constexpr int kMostLessonLines = 5;
inline constexpr size_t kLongestLesson = 160, kLongestLessonTitle = 80, kLongestDirective = 8000;

/// Why this line of a model may not go into this directive, for the person. Empty when it may. It has no link, and no command, path or
/// word about permissions that the directive does not have already.
std::string WhyNoLesson(const std::string& line, const std::string& directive);
int LessonLines(const std::string& directive);
/// The file with this line at the end of the lessons below the heading, or of the whole file without one. The same text when it has no place.
std::string WithLesson(const std::string& text, const std::string& heading, const std::string& line);
/// The file as it was before. The same text when the line is not there.
std::string WithoutLesson(const std::string& text, const std::string& heading, const std::string& line);

/// How one step goes with one model, from the numbers.
struct StepCount {
    std::string step, worker;
    /// Pieces that were handed in, and how many of them were good at the first try. Then the same since the directive changed.
    int handed = 0, first = 0, handedNow = 0, firstNow = 0;
    int checks = 0, unchecked = 0;
    int64_t in = 0, out = 0;
    double cost = 0;
    /// In a row: good at the first try, and not looked at since the last look.
    int row = 0, unseen = 0;
    std::string directive;
    /// This piece needs no look of a larger model: 8 in a row were good, and only each third one is checked then.
    bool IsEarned(const std::string& now) const;
};
/// `lines` is the file steps.jsonl. `corrected` gets how often the person opened a step again that was accepted.
std::vector<StepCount> CountSteps(const std::string& lines, const std::string& project, int* corrected = nullptr);

} // namespace next
