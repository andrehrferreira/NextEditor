#include "platform/ico_linux.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <stb_image.h>
#include <string>

// An .ico file is a list of images, each a PNG or a BMP without its first header. Every number comes from the file, so each one is
// checked before it is used.
// @ref https://learn.microsoft.com/en-us/previous-versions/ms997538(v=msdn.10)

namespace next {
namespace {

constexpr size_t kHeader = 6;
constexpr size_t kEntry = 16;
constexpr size_t kBitmapHeader = 40;
constexpr int kLargest = 1024;
constexpr unsigned char kPngStart[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};

uint32_t Number(const unsigned char* at, int bytes) {
    uint32_t value = 0;
    for (int i = 0; i < bytes; ++i) value |= uint32_t{at[i]} << (8 * i);
    return value;
}

/// The bytes of a row, which a BMP fills up to a whole number of 4.
size_t RowBytes(int width, int bits) { return (static_cast<size_t>(width) * bits + 31) / 32 * 4; }

Pixels ReadPng(const unsigned char* data, size_t size) {
    Pixels pixels;
    int width = 0, height = 0;
    if (!stbi_info_from_memory(data, static_cast<int>(size), &width, &height, nullptr) || width > kLargest || height > kLargest) return pixels;
    unsigned char* const loaded = stbi_load_from_memory(data, static_cast<int>(size), &width, &height, nullptr, 4);
    if (!loaded) return pixels;
    pixels = {width, height, {loaded, loaded + static_cast<size_t>(width) * height * 4}};
    stbi_image_free(loaded);
    return pixels;
}

/// The colors from the bottom row up, and after them one bit for each pixel that is 1 where nothing shows.
Pixels ReadBitmap(const unsigned char* data, size_t size) {
    if (size < kBitmapHeader) return {};
    const uint32_t header = Number(data, 4), compression = Number(data + 16, 4), used = Number(data + 32, 4);
    const int width = static_cast<int32_t>(Number(data + 4, 4)), height = static_cast<int32_t>(Number(data + 8, 4)) / 2; // it counts the mask too
    const int bits = static_cast<int>(Number(data + 14, 2));
    if (header < kBitmapHeader || header > size || compression != 0 || width <= 0 || height <= 0 || width > kLargest || height > kLargest) return {};
    if (bits != 1 && bits != 4 && bits != 8 && bits != 24 && bits != 32) return {};
    const size_t colors = bits > 8 ? 0 : used && used <= (1u << bits) ? used : size_t{1} << bits;
    const size_t row = RowBytes(width, bits), maskRow = RowBytes(width, 1);
    const size_t first = header + colors * 4, mask = first + row * height;
    if (mask > size) return {};
    const bool hasMask = mask + maskRow * height <= size;

    Pixels pixels{width, height, std::vector<unsigned char>(static_cast<size_t>(width) * height * 4)};
    bool hasAlpha = false;
    for (int y = 0; y < height; ++y) {
        const unsigned char* const from = data + first + static_cast<size_t>(height - 1 - y) * row;
        unsigned char* to = pixels.rgba.data() + static_cast<size_t>(y) * width * 4;
        for (int x = 0; x < width; ++x, to += 4) {
            const unsigned char* color = nullptr; // blue, green, red
            if (bits > 8) {
                color = from + static_cast<size_t>(x) * bits / 8;
            } else {
                const int index = from[static_cast<size_t>(x) * bits / 8] >> (8 - bits - (x * bits) % 8) & ((1 << bits) - 1);
                if (static_cast<size_t>(index) >= colors) return {};
                color = data + header + static_cast<size_t>(index) * 4;
            }
            to[0] = color[2], to[1] = color[1], to[2] = color[0];
            to[3] = bits == 32 ? color[3] : 255;
            hasAlpha |= bits == 32 && color[3] != 0;
        }
    }
    // An image of 32 bits says itself what shows. One without that, as the old ones, has only the mask.
    if (hasAlpha) return pixels;
    for (int y = 0; y < height; ++y) {
        const unsigned char* const from = hasMask ? data + mask + static_cast<size_t>(height - 1 - y) * maskRow : nullptr;
        for (int x = 0; x < width; ++x) pixels.rgba[(static_cast<size_t>(y) * width + x) * 4 + 3] = from && (from[x / 8] >> (7 - x % 8) & 1) ? 0 : 255;
    }
    return pixels;
}

} // namespace

bool IsIco(const std::filesystem::path& file) {
    std::string ending = file.extension().string();
    std::ranges::transform(ending, ending.begin(), [](unsigned char letter) { return std::tolower(letter); });
    return ending == ".ico";
}

Pixels ReadIco(const std::filesystem::path& file) { return ReadIcoBytes(ReadFile(file)); }

Pixels ReadIcoBytes(std::string_view content) {
    const auto* const data = reinterpret_cast<const unsigned char*>(content.data());
    const size_t size = content.size();
    if (size < kHeader || Number(data, 2) != 0 || Number(data + 2, 2) != 1) return {};
    const size_t count = std::min<size_t>(Number(data + 4, 2), (size - kHeader) / kEntry);
    size_t best = 0, from = 0, length = 0;
    for (size_t i = 0; i < count; ++i) {
        const unsigned char* const entry = data + kHeader + i * kEntry;
        const size_t width = entry[0] ? entry[0] : 256, height = entry[1] ? entry[1] : 256; // 0 stands for 256
        const size_t bytes = Number(entry + 8, 4), at = Number(entry + 12, 4);
        const size_t worth = width * height * 64 + std::min<size_t>(Number(entry + 6, 2), 63); // of two as large, the one with more colors
        if (at > size || bytes > size - at || worth <= best) continue;
        best = worth, from = at, length = bytes;
    }
    if (!length) return {};
    const bool isPng = length >= sizeof kPngStart && std::memcmp(data + from, kPngStart, sizeof kPngStart) == 0;
    return isPng ? ReadPng(data + from, length) : ReadBitmap(data + from, length);
}

} // namespace next
