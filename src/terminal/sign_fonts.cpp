#include "terminal/sign_fonts.h"
#include "platform/fonts.h"
#include "ui/emoji_font.h"
#include "ui/theme.h"
#include <algorithm>
#include <filesystem>
#include <imgui_internal.h>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace next {
namespace {

/// The letter of these fonts beside the one of the terminal, for the same height of the line.
constexpr float kOfLetter = 0.85f;
/// What a wide letter fills of its two cells.
constexpr float kOfWide = 0.95f;

struct SignFont {
    std::filesystem::path file;
    ImFont* font = nullptr;
    bool wasOpened = false;
};

/// Opens the file as memory, so that only the parts with the letters in use are read. The atlas needs it until the end.
ImFont* Open(const std::filesystem::path& file) {
    const std::span<const unsigned char> bytes = MapForever(file);
    if (bytes.empty()) return nullptr;
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(bytes.data()), static_cast<int>(bytes.size()), metric::kLine, &config);
}

std::vector<SignFont> FontsWith(Signs signs) {
    std::vector<SignFont> fonts;
    for (std::filesystem::path& file : FindSignFonts(signs)) fonts.push_back({std::move(file)});
    return fonts;
}

bool IsOfAsia(char32_t letter) { return (letter >= 0x1100 && letter < 0x1200) || (letter >= 0x2E80 && letter < 0xD7B0) || (letter >= 0xF900 && letter < 0xFB00) || (letter >= 0xFE10 && letter < 0xFFF0) || letter >= 0x20000; }
bool IsOfKorea(char32_t letter) { return (letter >= 0x1100 && letter < 0x1200) || (letter >= 0x3130 && letter < 0x3190) || (letter >= 0xAC00 && letter < 0xD7B0); }
/// Without a meaning in Unicode. The fonts of Windows and the one of the icons have pictures of their own there.
bool IsPrivate(char32_t letter) { return letter >= 0xE000 && letter < 0xF900; }

size_t missing = 0;

/// The first font that has the letter, or nullptr.
ImFont* FontOf(char32_t letter) {
    static std::vector<SignFont> signs = FontsWith(Signs::Usual), asia = FontsWith(Signs::Asia), korea = FontsWith(Signs::Korea);
    static std::unordered_map<char32_t, ImFont*> known;
    const auto [found, isNew] = known.try_emplace(letter, nullptr);
    if (!isNew || IsPrivate(letter)) return found->second;
    if (HasLetter(GetFonts().mono, static_cast<ImWchar>(letter))) return found->second = GetFonts().mono;
    for (SignFont& each : IsOfKorea(letter) ? korea : IsOfAsia(letter) ? asia : signs) {
        if (!std::exchange(each.wasOpened, true)) each.font = Open(each.file);
        if (each.font && each.font->IsGlyphInFont(static_cast<ImWchar>(letter))) return found->second = each.font;
    }
    ++missing;
    return nullptr;
}

} // namespace

size_t MissingSigns() { return missing; }

void DrawSign(char32_t letter, ImVec2 from, float room, float height, ImU32 tint) {
    ImFont* mono = GetFonts().mono;
    ImFont* font = FontOf(letter);
    const auto sign = static_cast<ImWchar>(font ? letter : IM_UNICODE_CODEPOINT_INVALID);
    if (!font || font == mono) return mono->RenderChar(ImGui::GetWindowDrawList(), height, from, tint, sign);
    const float usual = ImFloor(height * kOfLetter), advance = std::max(1.0f, font->GetFontBaked(usual)->FindGlyph(sign)->AdvanceX);
    const float size = std::max(1.0f, ImFloor(IsOfAsia(letter) ? usual * room * kOfWide / advance : std::min(usual, usual * room / advance)));
    const float left = std::max(0.0f, (room - advance * size / usual) * 0.5f);
    font->RenderChar(ImGui::GetWindowDrawList(), size, {from.x + left, from.y + mono->GetFontBaked(height)->Ascent - font->GetFontBaked(size)->Ascent}, tint, sign);
}

} // namespace next
