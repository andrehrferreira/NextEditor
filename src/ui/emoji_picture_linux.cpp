#include "platform/fonts.h"
#include "ui/emoji_picture.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <stb_image.h>
#include <stb_image_resize2.h>
#include <string_view>

namespace next {
namespace {

constexpr int kChannels = 4;

/// The font of Ubuntu has each emoji as a PNG of one size, in the tables CBLC and CBDT. A font that keeps them in another way has none here.
/// @ref https://learn.microsoft.com/typography/opentype/spec/cbdt
struct Font {
    std::span<const unsigned char> bytes;
    size_t letters = 0;  ///< The groups of cmap in its format 12.
    size_t places = 0;   ///< CBLC, which says where each picture is.
    size_t pictures = 0; ///< CBDT.
    size_t strike = 0;   ///< The one size of the pictures, in CBLC.

    /// 0 past the end, so that a damaged file has no pictures and nothing is read beside it.
    uint32_t Number(size_t at, int count) const {
        uint32_t value = 0;
        for (int i = 0; i < count; ++i) value = value << 8 | (at + static_cast<size_t>(i) < bytes.size() ? bytes[at + static_cast<size_t>(i)] : 0u);
        return value;
    }
    int Signed(size_t at) const { return static_cast<int8_t>(Number(at, 1)); }
};

size_t TableOf(const Font& font, std::string_view name) {
    for (size_t i = 0, count = font.Number(4, 2); i < count; ++i) {
        const size_t entry = 12 + i * 16;
        if (entry + 16 > font.bytes.size()) break;
        if (std::ranges::equal(font.bytes.subspan(entry, 4), name, [](unsigned char one, char other) { return one == static_cast<unsigned char>(other); })) return font.Number(entry + 8, 4);
    }
    return 0;
}

const Font& GetFont() {
    static const Font opened = [] {
        Font font;
        font.bytes = MapForever(FindEmojiFont());
        font.places = TableOf(font, "CBLC"), font.pictures = TableOf(font, "CBDT");
        const size_t map = TableOf(font, "cmap");
        if (!map || !font.places || !font.pictures || !font.Number(font.places + 4, 4)) return Font();
        font.strike = font.places + 8;
        for (size_t i = 0, count = font.Number(map + 2, 2); i < count; ++i)
            if (const size_t table = map + font.Number(map + 4 + i * 8 + 4, 4); font.Number(table, 2) == 12) font.letters = table + 12;
        return font.letters ? font : Font();
    }();
    return opened;
}

struct Stored {
    std::span<const unsigned char> png;
    int width = 0, height = 0;
    int left = 0;  ///< From the start of the letter.
    int above = 0; ///< Over the line of the letters.
    int advance = 0;
};

std::optional<Stored> Find(int index) {
    const Font& font = GetFont();
    const size_t list = font.places + font.Number(font.strike, 4);
    for (size_t i = 0, count = font.Number(font.strike + 8, 4); i < count; ++i) {
        const size_t entry = list + i * 8;
        if (entry + 8 > font.bytes.size()) break;
        const int first = static_cast<int>(font.Number(entry, 2)), last = static_cast<int>(font.Number(entry + 2, 2));
        if (index < first || index > last) continue;
        const size_t table = list + font.Number(entry + 4, 4), number = static_cast<size_t>(index - first);
        const uint32_t kind = font.Number(table, 2), format = font.Number(table + 2, 2);
        const int bytes = kind == 1 ? 4 : 2;
        const uint32_t unit = kind == 1 ? 1 : 2; // the short ones count in pairs
        if ((kind != 1 && kind != 3) || (format != 17 && format != 18)) return std::nullopt;
        const size_t from = font.Number(table + 8 + number * static_cast<size_t>(bytes), bytes) * unit, to = font.Number(table + 8 + (number + 1) * static_cast<size_t>(bytes), bytes) * unit;
        const size_t at = font.pictures + font.Number(table + 4, 4) + from, head = format == 17 ? 5 : 8;
        const size_t size = font.Number(at + head, 4);
        if (to <= from || at + head + 4 > font.bytes.size() || size > font.bytes.size() - (at + head + 4)) return std::nullopt;
        return Stored{font.bytes.subspan(at + head + 4, size), static_cast<int>(font.Number(at + 1, 1)), static_cast<int>(font.Number(at, 1)), font.Signed(at + 2), font.Signed(at + 3), static_cast<int>(font.Number(at + 4, 1))};
    }
    return std::nullopt;
}

/// The pictures are higher than the letters that they are made for, so here one is as high as its letter: two cells wide beside code.
float ScaleOf(const Stored& stored, float size) { return size / static_cast<float>(std::max(1, stored.height)); }

} // namespace

bool OpenEmoji() { return !GetFont().bytes.empty(); }

int IndexOfEmoji(char32_t letter) {
    const Font& font = GetFont();
    size_t low = 0, high = std::min<size_t>(font.Number(font.letters, 4), font.bytes.size() / 12);
    while (low < high) {
        const size_t middle = (low + high) / 2, group = font.letters + 4 + middle * 12;
        const uint32_t first = font.Number(group, 4), last = font.Number(group + 4, 4);
        if (letter < first) high = middle;
        else if (letter > last) low = middle + 1;
        else {
            const int index = static_cast<int>(font.Number(group + 8, 4) + (letter - first));
            return Find(index) ? index : 0;
        }
    }
    return 0;
}

std::optional<float> AdvanceOfEmoji(int index, float size) {
    const std::optional<Stored> stored = Find(index);
    if (!stored) return std::nullopt;
    return static_cast<float>(stored->advance) * ScaleOf(*stored, size);
}

EmojiPicture DrawEmoji(int index, float size) {
    const std::optional<Stored> stored = Find(index);
    if (!stored) return {};
    int width = 0, height = 0, channels = 0;
    const std::unique_ptr<stbi_uc, void (*)(void*)> whole(stbi_load_from_memory(stored->png.data(), static_cast<int>(stored->png.size()), &width, &height, &channels, kChannels), stbi_image_free);
    if (!whole) return {};
    const float scale = ScaleOf(*stored, size);
    EmojiPicture picture;
    picture.hasColour = true;
    picture.left = static_cast<int>(std::lround(static_cast<float>(stored->left) * scale)), picture.top = -static_cast<int>(std::lround(static_cast<float>(stored->above) * scale));
    picture.width = std::max(1, static_cast<int>(std::lround(static_cast<float>(width) * scale))), picture.height = std::max(1, static_cast<int>(std::lround(static_cast<float>(height) * scale)));
    picture.pixels.resize(static_cast<size_t>(picture.width) * static_cast<size_t>(picture.height) * kChannels);
    if (!stbir_resize_uint8_srgb(whole.get(), width, height, 0, picture.pixels.data(), picture.width, picture.height, 0, STBIR_RGBA)) return {};
    return picture;
}

} // namespace next
