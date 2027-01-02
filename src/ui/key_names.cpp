#include "ui/key_names.h"
#include <algorithm>
#include <cctype>
#include <utility>
#include <imgui_internal.h>
#ifdef _WIN32
#include <windows.h>
#endif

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
#ifdef _WIN32
constexpr std::pair<ImGuiKey, UINT> kPlaces[] = {{ImGuiKey_GraveAccent, 0x29}, {ImGuiKey_Minus, 0x0C}, {ImGuiKey_Equal, 0x0D}, {ImGuiKey_LeftBracket, 0x1A}, {ImGuiKey_RightBracket, 0x1B},
                                                 {ImGuiKey_Backslash, 0x2B}, {ImGuiKey_Semicolon, 0x27}, {ImGuiKey_Apostrophe, 0x28}, {ImGuiKey_Slash, 0x35}};
#endif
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
#ifdef _WIN32
    const auto place = std::ranges::find(kPlaces, static_cast<ImGuiKey>(keys & ~ImGuiMod_Mask_), &std::pair<ImGuiKey, UINT>::first);
    if (place == std::end(kPlaces)) return text;
    constexpr UINT kIsDead = 0x80000000, kLastWithPicture = 0x24F; // what the font of the editor has
    const UINT letter = MapVirtualKeyW(MapVirtualKeyW(place->second, MAPVK_VSC_TO_VK), MAPVK_VK_TO_CHAR) & ~kIsDead;
    if (letter <= ' ' || letter > kLastWithPicture) return text;
    char sign[5] = {};
    ImTextCharToUtf8(sign, letter);
    text.pop_back(); // each of these keys has a name of one letter
    return text += sign;
#else
    return text;
#endif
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
