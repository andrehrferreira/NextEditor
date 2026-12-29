#include <windows.h>

#include "ui/emoji_picture.h"
#include <algorithm>
#include <cmath>
#include <dwrite_2.h>
#include <filesystem>
#include <wrl/client.h>

namespace next {
namespace {

using Microsoft::WRL::ComPtr;

constexpr size_t kChannels = 4;

struct Emoji {
    ComPtr<IDWriteFactory2> factory;
    ComPtr<IDWriteFontFace> face;
    float unitsOfLetter = 1;
};

Emoji Open() {
    Emoji emoji;
    const HMODULE library = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) return {};
    const auto create = reinterpret_cast<decltype(&DWriteCreateFactory)>(reinterpret_cast<void (*)()>(GetProcAddress(library, "DWriteCreateFactory")));
    if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), reinterpret_cast<IUnknown**>(emoji.factory.GetAddressOf())))) return {};
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    ComPtr<IDWriteFontFile> file;
    if (FAILED(emoji.factory->CreateFontFileReference((std::filesystem::path(windows) / "Fonts/seguiemj.ttf").c_str(), nullptr, &file))) return {};
    if (FAILED(emoji.factory->CreateFontFace(DWRITE_FONT_FACE_TYPE_TRUETYPE, 1, file.GetAddressOf(), 0, DWRITE_FONT_SIMULATIONS_NONE, &emoji.face))) return {};
    DWRITE_FONT_METRICS metrics;
    emoji.face->GetMetrics(&metrics);
    emoji.unitsOfLetter = metrics.designUnitsPerEm;
    return emoji;
}

const Emoji& GetEmoji() {
    static const Emoji emoji = Open();
    return emoji;
}

struct Tint {
    float red = 1, green = 1, blue = 1, cover = 1;
};

/// One colour of a picture: how much of each pixel it covers.
struct Layer {
    RECT box = {};
    std::vector<BYTE> cover;
    Tint tint;
};

std::optional<Layer> LayerOf(const DWRITE_GLYPH_RUN& run, float x, float y, const Tint& tint) {
    ComPtr<IDWriteGlyphRunAnalysis> shape;
    if (FAILED(GetEmoji().factory->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DISABLED,
                                                          DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, x, y, &shape)))
        return std::nullopt;
    Layer layer;
    layer.tint = tint;
    if (FAILED(shape->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &layer.box)) || IsRectEmpty(&layer.box)) return std::nullopt;
    layer.cover.resize(static_cast<size_t>(layer.box.right - layer.box.left) * static_cast<size_t>(layer.box.bottom - layer.box.top));
    if (FAILED(shape->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &layer.box, layer.cover.data(), static_cast<UINT32>(layer.cover.size())))) return std::nullopt;
    return layer;
}

/// From the back to the front. `hasColour` is false for a sign that the font has only as a shape: it takes the colour of the text.
std::vector<Layer> LayersOf(UINT16 index, float size, bool& hasColour) {
    DWRITE_GLYPH_RUN run = {};
    run.fontFace = GetEmoji().face.Get();
    run.fontEmSize = size;
    run.glyphCount = 1;
    run.glyphIndices = &index;
    std::vector<Layer> layers;
    const auto add = [&](std::optional<Layer> layer) {
        if (layer) layers.push_back(std::move(*layer));
    };
    ComPtr<IDWriteColorGlyphRunEnumerator> colours;
    hasColour = SUCCEEDED(GetEmoji().factory->TranslateColorGlyphRun(0, 0, &run, nullptr, DWRITE_MEASURING_MODE_NATURAL, nullptr, 0, &colours));
    if (!hasColour) add(LayerOf(run, 0, 0, {}));
    BOOL hasMore = FALSE;
    while (hasColour && SUCCEEDED(colours->MoveNext(&hasMore)) && hasMore) {
        const DWRITE_COLOR_GLYPH_RUN* each = nullptr;
        if (FAILED(colours->GetCurrentRun(&each))) break;
        constexpr UINT16 kOfText = 0xFFFF;
        const DWRITE_COLOR_F& own = each->runColor;
        add(LayerOf(each->glyphRun, each->baselineOriginX, each->baselineOriginY, each->paletteIndex == kOfText ? Tint{} : Tint{own.r, own.g, own.b, own.a}));
    }
    return layers;
}

/// Puts the layers over each other. The pixels around the picture have its colour too, so that no dark edge comes in between two pixels.
std::vector<BYTE> Blend(const std::vector<Layer>& layers, const RECT& box) {
    const auto width = static_cast<size_t>(box.right - box.left), height = static_cast<size_t>(box.bottom - box.top);
    std::vector<float> sum(width * height * kChannels); // the colours are multiplied by the cover
    for (const Layer& layer : layers) {
        const auto row = static_cast<size_t>(layer.box.right - layer.box.left);
        const auto left = static_cast<size_t>(layer.box.left - box.left), top = static_cast<size_t>(layer.box.top - box.top);
        const float tint[] = {layer.tint.red, layer.tint.green, layer.tint.blue, 1};
        for (size_t i = 0; i < layer.cover.size(); ++i) {
            const float cover = static_cast<float>(layer.cover[i]) / 255 * layer.tint.cover;
            float* pixel = &sum[((top + i / row) * width + left + i % row) * kChannels];
            for (size_t channel = 0; channel < kChannels; ++channel) pixel[channel] = tint[channel] * cover + pixel[channel] * (1 - cover);
        }
    }
    const Tint& back = layers.front().tint;
    const float edge[] = {back.red, back.green, back.blue};
    const auto byteOf = [](float value) { return static_cast<BYTE>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255)); };
    std::vector<BYTE> pixels(sum.size());
    for (size_t pixel = 0; pixel < sum.size(); pixel += kChannels) {
        const float cover = sum[pixel + 3];
        for (size_t channel = 0; channel < 3; ++channel) pixels[pixel + channel] = byteOf(cover > 0 ? sum[pixel + channel] / cover : edge[channel]);
        pixels[pixel + 3] = byteOf(cover);
    }
    return pixels;
}

} // namespace

bool OpenEmoji() { return GetEmoji().face != nullptr; }

int IndexOfEmoji(char32_t letter) {
    const UINT32 code = letter;
    UINT16 index = 0;
    return SUCCEEDED(GetEmoji().face->GetGlyphIndices(&code, 1, &index)) ? index : 0;
}

std::optional<float> AdvanceOfEmoji(int index, float size) {
    const auto glyph = static_cast<UINT16>(index);
    DWRITE_GLYPH_METRICS metrics;
    if (FAILED(GetEmoji().face->GetDesignGlyphMetrics(&glyph, 1, &metrics))) return std::nullopt;
    return static_cast<float>(metrics.advanceWidth) * size / GetEmoji().unitsOfLetter;
}

EmojiPicture DrawEmoji(int index, float size) {
    EmojiPicture picture;
    const std::vector<Layer> layers = LayersOf(static_cast<UINT16>(index), size, picture.hasColour);
    if (layers.empty()) return picture;
    RECT box = layers.front().box;
    for (const Layer& layer : layers) {
        const RECT before = box;
        UnionRect(&box, &before, &layer.box);
    }
    InflateRect(&box, 1, 1);
    picture.left = box.left, picture.top = box.top, picture.width = box.right - box.left, picture.height = box.bottom - box.top;
    picture.pixels = Blend(layers, box);
    return picture;
}

} // namespace next
