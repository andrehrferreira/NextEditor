#include "ui/key_names.h"
#include "ui/key_letter.h"
#include <algorithm>
#include <cctype>
#include <utility>
#include <imgui_internal.h>

namespace next {
namespace {

struct Sign {
    ImGuiKey key;
    std::string_view name;
};
/// Keys that ImGui names with a word and the keyboard with a sign.
constexpr Sign kSigns[] = {{ImGuiKey_GraveAccent, "`"}, {ImGuiKey_Comma, ","},        {ImGuiKey_Period, "."},     {ImGuiKey_Slash, "/"},      {ImGuiKey_Backslash, "\\"}, {ImGuiKey_Semicolon, ";"},
                           {ImGuiKey_Apostrophe, "'"},  {ImGuiKey_LeftBracket, "["}, {ImGuiKey_RightBracket, "]"}, {ImGuiKey_Minus, "-"}, {ImGuiKey_Equal, "="}};
/// Where the keys are that ImGui knows by their place. The others it knows by their letter.
constexpr std::pair<ImGuiKey, unsigned int> kPlaces[] = {{ImGuiKey_GraveAccent, 0x29}, {ImGuiKey_Minus, 0x0C}, {ImGuiKey_Equal, 0x0D}, {ImGuiKey_LeftBracket, 0x1A}, {ImGuiKey_RightBracket, 0x1B},
                                                 {ImGuiKey_Backslash, 0x2B}, {ImGuiKey_Semicolon, 0x27}, {ImGuiKey_Apostrophe, 0x28}, {ImGuiKey_Slash, 0x35}};
constexpr Sign kModifiers[] = {{ImGuiMod_Ctrl, "Ctrl"}, {ImGuiMod_Shift, "Shift"}, {ImGuiMod_Alt, "Alt"}, {ImGuiMod_Super, "Super"}};

bool IsSame(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, {}, [](unsigned char letter) { return std::tolower(letter); }, [](unsigned char letter) { return std::tolower(letter); });
}

} // namespace

std::string NameOfKeys(ImGuiKeyChord keys) {
    std::string text = ImGui::GetKeyChordName(keys);
    const auto sign = std::ranges::find(kSigns, static_cast<ImGuiKey>(keys & ~ImGuiMod_Mask_), &Sign::key);
    if (sign == std::end(kSigns)) return text;
    text.resize(text.size() - std::string_view(ImGui::GetKeyName(sign->key)).size());
    return text.append(sign->name);
}

std::string LabelOfKeys(ImGuiKeyChord keys) {
    std::string text = NameOfKeys(keys);
    const auto place = std::ranges::find(kPlaces, static_cast<ImGuiKey>(keys & ~ImGuiMod_Mask_), &std::pair<ImGuiKey, unsigned int>::first);
    if (place == std::end(kPlaces)) return text;
    constexpr unsigned int kLastWithPicture = 0x24F; // what the font of the editor has
    const unsigned int letter = LetterAtPlace(place->second);
    if (letter <= ' ' || letter > kLastWithPicture) return text;
    char sign[5] = {};
    ImTextCharToUtf8(sign, letter);
    text.pop_back(); // each of these keys has a name of one letter
    return text += sign;
}

ImGuiKey KeyNamed(std::string_view name) {
    for (const Sign& modifier : kModifiers)
        if (IsSame(modifier.name, name)) return modifier.key;
    if (const auto sign = std::ranges::find(kSigns, name, &Sign::name); sign != std::end(kSigns)) return sign->key;
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key)
        if (IsSame(ImGui::GetKeyName(static_cast<ImGuiKey>(key)), name)) return static_cast<ImGuiKey>(key);
    return ImGuiKey_None;
}

} // namespace next
