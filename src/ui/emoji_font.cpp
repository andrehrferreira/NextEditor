#include "ui/emoji_font.h"
#include "ui/emoji_picture.h"
#include "ui/theme.h"
#include <algorithm>
#include <cmath>
#include <imgui_internal.h>
#include <optional>

namespace next {
namespace {

/// Stands for the index of a letter that only joins or changes others and has no picture. No font has so many.
constexpr int kUnseen = 0x10000;

EmojiCount g_count;

/// The two forms of a sign, the joiner of a family, the tones of a skin, and the letters of the flags of regions.
bool IsUnseen(ImWchar letter) {
    return letter == 0x200D || letter == 0xFE0E || letter == 0xFE0F || (letter >= 0x1F3FB && letter <= 0x1F3FF) || (letter >= 0xE0020 && letter < 0xE0080);
}
/// Where Unicode has emoji and the signs beside them. A letter of another place must not open the file.
bool CanBeEmoji(ImWchar letter) { return (letter >= 0x203C && letter < 0x2C00) || (letter >= 0x3030 && letter < 0x3300) || (letter >= 0x1F000 && letter < 0x1FC00); }

// ─── What ImGui asks ────────────────────────────────────────────────────────

int IndexOf(ImFontAtlas*, ImFontConfig*, ImWchar letter) {
    if (IsUnseen(letter)) return kUnseen;
    if (!CanBeEmoji(letter) || !(g_count.isOpen = OpenEmoji())) return 0;
    return IndexOfEmoji(letter);
}

bool Load(ImFontAtlas* atlas, ImFontConfig* config, ImFontBaked* baked, void*, int found, ImFontGlyph* glyph, float* onlyAdvance) {
    const float size = baked->Size * metric::kText / metric::kLine; // of the letter, as the faces of theme.cpp have it
    float own = 0, advance = 0;
    if (found != kUnseen) {
        const std::optional<float> width = AdvanceOfEmoji(found, size);
        if (!width) return false;
        advance = own = *width;
        // In the face of the code a sign takes whole cells, so that the columns after it stay where they are.
        if (const float cell = baked->OwnerFont == GetFonts().mono ? baked->GetCharAdvance('0') : 0; cell > 0) advance = cell * std::max(1.0f, std::round(own / cell));
    }
    if (onlyAdvance) {
        *onlyAdvance = advance;
        return true;
    }
    glyph->AdvanceX = advance;
    if (found == kUnseen) return true;
    const float density = config->RasterizerDensity * baked->RasterizerDensity;
    const EmojiPicture picture = DrawEmoji(found, size * density);
    if (picture.pixels.empty()) return true;
    const ImFontAtlasRectId place = ImFontAtlasPackAddRect(atlas, picture.width, picture.height);
    if (place == ImFontAtlasRectId_Invalid) return false;
    const float left = std::round((advance - own) / 2), base = std::round(baked->Ascent);
    glyph->X0 = left + static_cast<float>(picture.left) / density;
    glyph->Y0 = base + static_cast<float>(picture.top) / density;
    glyph->X1 = left + static_cast<float>(picture.left + picture.width) / density;
    glyph->Y1 = base + static_cast<float>(picture.top + picture.height) / density;
    glyph->Visible = true;
    glyph->Colored = picture.hasColour;
    glyph->PackId = place;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, config, glyph, ImFontAtlasPackGetRect(atlas, place), picture.pixels.data(), ImTextureFormat_RGBA32, picture.width * 4);
    ++g_count.drawn;
    g_count.coloured += picture.hasColour;
    return true;
}

const ImFontLoader* Loader() {
    static const ImFontLoader loader = [] {
        ImFontLoader made;
        made.Name = "emoji of the system";
        made.FontSrcGetGlyphIndexFromCodepoint = IndexOf;
        made.FontBakedLoadGlyph = Load;
        return made;
    }();
    return &loader;
}

} // namespace

void MergeEmoji(ImFont* face) {
    ImFontConfig config;
    config.MergeMode = true;
    config.DstFont = face;
    config.SizePixels = metric::kLine;
    config.FontLoader = Loader();
    face->OwnerAtlas->AddFont(&config);
}

bool HasLetter(ImFont* face, ImWchar letter) {
    ImFontAtlas* atlas = face->OwnerAtlas;
    return std::ranges::any_of(face->Sources, [&](ImFontConfig* source) {
        const ImFontLoader* loader = source->FontLoader ? source->FontLoader : atlas->FontLoader;
        return loader != Loader() && loader->FontSrcGetGlyphIndexFromCodepoint(atlas, source, letter) != 0;
    });
}

const EmojiCount& CountEmoji() { return g_count; }

} // namespace next
