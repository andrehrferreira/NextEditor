#include "nexthost/services/work_checks.h"
#include "nexthost/services/project_files.h"
#include "nexthost/services/replies.h"
#include "platform/secrets.h"
#include <algorithm>
#include <format>
#include <stdexcept>

namespace next::services {
namespace {

constexpr int kMostImages = 10;
/// Of a sound, as ElevenLabs takes it.
constexpr double kShortestSound = 0.5, kLongestSound = 30;
constexpr size_t kMostQuestions = 50, kMostOptions = 50, kFewestLevels = 2, kMostLevels = 10, kMostFiles = 20;

/// The most letters that every service of a kind takes, or nearly every one. A service says itself when it wants less.
size_t LongestPrompt(Kind kind) { return kind == Kind::Image ? 32000 : kind == Kind::Model3d ? 800 : 10000; }

/// "1024x1024", or nothing.
bool IsSize(const std::string& size) {
    const size_t middle = size.find('x');
    const auto isNumber = [](std::string_view part) { return !part.empty() && part.size() <= 4 && std::ranges::all_of(part, [](char letter) { return letter >= '0' && letter <= '9'; }); };
    return size.empty() || (middle != std::string::npos && isNumber(std::string_view(size).substr(0, middle)) && isNumber(std::string_view(size).substr(middle + 1)));
}

} // namespace

void CheckMaking(const Work& work, size_t pictures, int count) {
    const char* words = work.kind == Kind::Speech ? "text" : "prompt";
    const bool isFromPictures = work.kind == Kind::Model3d && pictures;
    if (isFromPictures && !work.prompt.empty()) throw std::runtime_error("Give a prompt or pictures, not both: from pictures the services take no text");
    if (!isFromPictures && work.prompt.empty()) throw std::runtime_error(std::format("The {} is empty", words));
    if (work.prompt.size() > LongestPrompt(work.kind)) throw std::runtime_error(std::format("The {} is longer than {} bytes", words, LongestPrompt(work.kind)));
    if (!IsSize(work.size)) throw std::runtime_error("The size has to be as 1024x1024");
    // It goes into the address of the request, where "../user" would use the key for something else.
    if (!work.voice.empty() && !IsPlainName(work.voice)) throw std::runtime_error("The voice is its id at the service, only letters and digits");
    if (work.seconds != 0 && !(work.seconds >= kShortestSound && work.seconds <= kLongestSound)) throw std::runtime_error(std::format("The seconds go from {} to {}", kShortestSound, kLongestSound));
    if (count < 1 || count > kMostImages) throw std::runtime_error(std::format("The count goes from 1 to {}", kMostImages));
}

size_t CheckAsking(const Work& work, size_t files) {
    if (work.kind == Kind::Chat ? work.prompt.empty() : work.questions.empty() || std::ranges::contains(work.questions, "")) throw std::runtime_error("The question is empty");
    if (work.questions.size() > kMostQuestions) throw std::runtime_error(std::format("At most {} questions in one call", kMostQuestions));
    if (!work.options.empty() && !work.levels.empty()) throw std::runtime_error("Give options or levels, not both");
    if (work.options.size() == 1 || work.options.size() > kMostOptions) throw std::runtime_error(std::format("The options are 2 to {}", kMostOptions));
    if (!work.levels.empty() && (work.levels.size() < kFewestLevels || work.levels.size() > kMostLevels)) throw std::runtime_error(std::format("The levels are {} to {}", kFewestLevels, kMostLevels));
    if (files > kMostFiles) throw std::runtime_error(std::format("At most {} files in one call", kMostFiles));
    std::string words = work.prompt;
    for (const std::vector<std::string>* each : {&work.questions, &work.options, &work.levels})
        for (const std::string& text : *each) words += "\n" + text;
    CheckWords(words);
    return words.size();
}

void CheckWords(std::string_view words) {
    if (words.size() > kMostText) throw std::runtime_error(std::format("The text is longer than {} KB", kMostText >> 10));
    if (HasKey(words)) throw std::runtime_error("The text has something in it that looks like a key, and those never go to a service");
}

} // namespace next::services
