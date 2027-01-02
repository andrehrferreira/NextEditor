#include "nexthost/assistant/project_names.h"
#include "nexthost/assistant/words.h"
#include "nextvoice/words.h"
#include <string>

namespace next {
namespace {

/// So much of the sound of a name may be another one. Measured: "S3D" and "E73D" were written for "Assets3D".
constexpr size_t kMostWrong = 3, kOfLetters = 5;

/// The words in one, with digits for the words of numbers.
std::string Joined(std::string_view text) {
    std::string joined;
    for (const std::string& word : voice::Words(std::string(text))) joined += DigitOf(word).value_or(word);
    return joined;
}

} // namespace

bool IsNameOf(std::string_view said, std::string_view project) {
    const std::string name = Joined(project);
    // Letters that are not Latin have no plain ones, so there only the words themselves are the name.
    return name.empty() ? !PlainWords(project).empty() && PlainWords(said) == PlainWords(project) : Joined(said) == name;
}

int SoundDistance(std::string_view said, std::string_view project) {
    const std::string sound = voice::SoundOf(Joined(said)), wanted = voice::SoundOf(Joined(project));
    if (sound.empty() || wanted.empty()) return -1;
    const size_t distance = voice::Distance(sound, wanted);
    return distance * kOfLetters <= wanted.size() * kMostWrong ? static_cast<int>(distance) : -1;
}

bool IsNearlyNameOf(std::string_view said, std::string_view project) {
    const int distance = SoundDistance(said, project);
    return distance >= 0 && static_cast<size_t>(distance) * 3 <= voice::SoundOf(Joined(project)).size();
}

} // namespace next
