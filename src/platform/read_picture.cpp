#include <windows.h>

#include <initguid.h>

#include "platform/read_picture.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <d2d1_3.h>
#include <format>
#include <new>
#include <objidl.h>
#include <optional>
#include <string_view>
#include <wincodec.h>
#include <wrl/client.h>

namespace next {
namespace {

using Microsoft::WRL::ComPtr;

constexpr int kChannels = 4;
/// With 4 bytes for each one, and a third more on the card for the smaller copies.
constexpr uint64_t kMostPixels = 100'000'000;
/// The longest side that Direct3D 11 takes.
constexpr UINT kLongestSide = 16384;
/// A drawing gets at least so many pixels, so that it stays sharp when it is made larger.
constexpr float kDrawingSide = 2048;
constexpr float kLongestDrawing = 4096;
/// The size of a drawing that does not say its own.
constexpr float kUsualDrawing = 512;

struct ComTurn {
    ComTurn() : isOpen(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~ComTurn() {
        if (isOpen) CoUninitialize();
    }
    ComTurn(const ComTurn&) = delete;
    ComTurn& operator=(const ComTurn&) = delete;
    bool isOpen;
};

PictureRead Problem(std::string problem, std::string detail) {
    PictureRead read;
    read.problem = std::move(problem), read.detail = std::move(detail);
    return read;
}

PictureRead Damaged() { return Problem("This picture is damaged", "A part of the file is missing or broken"); }

/// All the pixels as RGBA. False when a part of the file is missing.
bool TakePixels(IWICImagingFactory* factory, IWICBitmapSource* source, PictureRead& read) {
    ComPtr<IWICFormatConverter> converter;
    UINT width = 0, height = 0;
    if (FAILED(factory->CreateFormatConverter(&converter)) || FAILED(converter->Initialize(source, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) ||
        FAILED(converter->GetSize(&width, &height)))
        return false;
    Pixels& pixels = read.pixels;
    pixels.width = static_cast<int>(width), pixels.height = static_cast<int>(height);
    pixels.rgba.resize(size_t{width} * height * kChannels);
    if (FAILED(converter->CopyPixels(nullptr, width * kChannels, static_cast<UINT>(pixels.rgba.size()), pixels.rgba.data()))) return false;
    read.isTransparent = IsTransparent(pixels.rgba);
    return true;
}

// ─── Drawings ───────────────────────────────────────────────────────────────

/// The first tag of an .svg, empty when the text is not one.
std::string_view RootOf(std::string_view text) {
    if (text.substr(0, 1024).contains('\0')) return {};
    const size_t start = text.find("<svg");
    return start == std::string_view::npos ? std::string_view() : text.substr(start, text.find('>', start) - start);
}

std::string_view AttributeOf(std::string_view tag, std::string_view name) {
    for (size_t at = tag.find(name); at != std::string_view::npos; at = tag.find(name, at + 1)) {
        const size_t mark = at + name.size();
        if (at == 0 || !std::string_view(" \t\r\n").contains(tag[at - 1]) || mark + 1 >= tag.size() || tag[mark] != '=') continue;
        const size_t end = tag.find(tag[mark + 1], mark + 2);
        if (end != std::string_view::npos) return tag.substr(mark + 2, end - mark - 2);
    }
    return {};
}

/// A length in pixels, 0 for one that depends on what is around the drawing.
float LengthOf(std::string_view text) {
    constexpr std::pair<std::string_view, float> kUnits[] = {{"", 1.0f}, {"px", 1.0f}, {"in", 96.0f}, {"cm", 96 / 2.54f}, {"mm", 96 / 25.4f}, {"pt", 96 / 72.0f}, {"pc", 16.0f}};
    const std::string copy(text);
    char* end = nullptr;
    const float number = std::strtof(copy.c_str(), &end);
    std::string_view unit(end);
    while (unit.ends_with(' ')) unit.remove_suffix(1);
    const auto* known = std::ranges::find(kUnits, unit, &std::pair<std::string_view, float>::first);
    return known == std::end(kUnits) || !std::isfinite(number) ? 0 : std::max(number, 0.0f) * known->second;
}

D2D1_SIZE_F SizeOf(std::string_view root) {
    D2D1_SIZE_F size{LengthOf(AttributeOf(root, "width")), LengthOf(AttributeOf(root, "height"))}, box{};
    std::string numbers(AttributeOf(root, "viewBox"));
    std::ranges::replace(numbers, ',', ' ');
    char* at = numbers.data();
    std::strtof(at, &at), std::strtof(at, &at);
    box.width = std::strtof(at, &at), box.height = std::strtof(at, &at);
    if (!(box.width > 0 && box.height > 0) || !std::isfinite(box.width) || !std::isfinite(box.height)) box = {kUsualDrawing, kUsualDrawing};
    if (size.width > 0 && size.height <= 0) size.height = size.width * box.height / box.width;
    else if (size.height > 0 && size.width <= 0) size.width = size.height * box.width / box.height;
    else if (size.width <= 0) size = box;
    return size;
}

/// Without the lines before the drawing: Windows refuses a text with a DOCTYPE, which many programs write.
std::string_view WithoutStart(std::string_view text) { return text.substr(text.find("<svg")); }

/// How many tags are inside of each other. Windows would go as deep, until the thread has no room.
int DepthOf(std::string_view text) {
    int depth = 0, deepest = 0;
    for (size_t at = text.find('<'); at != std::string_view::npos && at + 1 < text.size(); at = text.find('<', at + 1)) {
        if (text.substr(at).starts_with("<!--")) {
            at = std::min(text.find("-->", at), text.size() - 1);
        } else if (text[at + 1] == '/') {
            --depth;
        } else if (text[at + 1] != '!' && text[at + 1] != '?') {
            const size_t end = text.find('>', at);
            if (end != std::string_view::npos && text[end - 1] != '/') deepest = std::max(deepest, ++depth);
        }
    }
    return deepest;
}

/// What Windows leaves out of a drawing without a word.
std::string MissingIn(std::string_view text) {
    constexpr std::pair<std::string_view, std::string_view> kLeftOut[] = {{"<text", "text"}, {"<style", "styles"}, {"<filter", "filters"}, {"<mask", "masks"}, {"<foreignObject", "HTML"}};
    std::string missing;
    for (const auto& [tag, name] : kLeftOut)
        if (text.contains(tag)) missing += (missing.empty() ? "Shown without its " : ", ") + std::string(name);
    return missing;
}

PictureRead ReadDrawing(IWICImagingFactory* factory, std::string_view text, std::string_view root) {
    constexpr int kDeepest = 200;
    const D2D1_SIZE_F own = SizeOf(root);
    const float longest = std::max(own.width, own.height), scale = std::clamp(kDrawingSide / longest, 1.0f, std::max(kLongestDrawing / longest, 1e-6f));
    const UINT width = static_cast<UINT>(std::max(std::ceil(own.width * scale), 1.0f)), height = static_cast<UINT>(std::max(std::ceil(own.height * scale), 1.0f));
    if (DepthOf(text) > kDeepest) return Problem("This drawing cannot be shown", std::format("It has more than {} parts inside of each other", kDeepest));
    PictureRead read;
    read.width = std::max(static_cast<int>(std::lround(own.width)), 1), read.height = std::max(static_cast<int>(std::lround(own.height)), 1);
    read.isDrawing = true, read.note = MissingIn(text);

    const std::string_view drawing = WithoutStart(text);
    ComPtr<ID2D1Factory> drawer;
    ComPtr<IWICBitmap> page;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1DeviceContext5> context;
    ComPtr<IWICStream> stream;
    ComPtr<ID2D1SvgDocument> document;
    const D2D1_RENDER_TARGET_PROPERTIES properties{D2D1_RENDER_TARGET_TYPE_SOFTWARE, {DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_UNKNOWN}, 96, 96, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, IID_PPV_ARGS(&drawer))) || FAILED(factory->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &page)) ||
        FAILED(drawer->CreateWicBitmapRenderTarget(page.Get(), properties, &target)) || FAILED(target.As(&context)))
        return Problem("This drawing cannot be shown", "This version of Windows does not draw SVG");
    if (FAILED(factory->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(drawing.data())), static_cast<DWORD>(drawing.size()))) ||
        FAILED(context->CreateSvgDocument(stream.Get(), own, &document)))
        return Problem("This drawing is damaged", "Something in the text of the file is not right");
    context->BeginDraw();
    context->Clear(D2D1_COLOR_F{0, 0, 0, 0});
    context->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));
    context->DrawSvgDocument(document.Get());
    if (FAILED(context->EndDraw()) || !TakePixels(factory, page.Get(), read)) return Problem("This drawing cannot be shown", "Windows could not draw it");
    return read;
}

// ─── Pictures ───────────────────────────────────────────────────────────────

uint32_t NumberAt(std::string_view bytes, size_t at, bool startsLarge) {
    uint32_t number = 0;
    for (size_t i = 0; i < 4; ++i) number = number << 8 | static_cast<unsigned char>(bytes[at + (startsLarge ? i : 3 - i)]);
    return number;
}

/// The end of the file is missing. Windows reads such a file without a word and leaves the rest black.
bool IsCut(std::string_view bytes) {
    constexpr std::string_view kPng = "\x89PNG\r\n\x1a\n", kJpeg = "\xff\xd8\xff", kJpegEnd = "\xff\xd9";
    if (bytes.starts_with(kJpeg)) return bytes.rfind(kJpegEnd) == std::string_view::npos;
    if (bytes.starts_with("RIFF")) return bytes.size() < 12 || uint64_t{NumberAt(bytes, 4, false)} + 8 > bytes.size();
    if (!bytes.starts_with(kPng)) return false;
    // Each part is its length, four letters, the content and a sum of four bytes. The last one is IEND.
    for (uint64_t at = kPng.size(); at + 12 <= bytes.size(); at += uint64_t{NumberAt(bytes, at, true)} + 12)
        if (bytes.substr(at + 4, 4) == "IEND") return false;
    return true;
}

/// An icon has the same picture in many sizes, and the largest one with the most colors is the one to see. The others show
/// their first picture.
UINT BestFrame(IWICBitmapDecoder* decoder) {
    UINT count = 0, best = 0;
    GUID kind{};
    if (FAILED(decoder->GetContainerFormat(&kind)) || kind != GUID_ContainerFormatIco || FAILED(decoder->GetFrameCount(&count))) return 0;
    uint64_t most = 0;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IWICBitmapFrameDecode> frame;
        UINT width = 0, height = 0;
        if (SUCCEEDED(decoder->GetFrame(i, &frame)) && SUCCEEDED(frame->GetSize(&width, &height)) && uint64_t{width} * height > most) most = uint64_t{width} * height, best = i;
    }
    return best;
}

/// How a camera was held, as the file says it.
WICBitmapTransformOptions TurnOf(IWICBitmapFrameDecode* frame) {
    ComPtr<IWICMetadataQueryReader> metadata;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (FAILED(frame->GetMetadataQueryReader(&metadata)) || FAILED(metadata->GetMetadataByName(L"System.Photo.Orientation", &value)) || value.vt != VT_UI2) return PropVariantClear(&value), WICBitmapTransformRotate0;
    switch (value.uiVal) {
    case 2: return WICBitmapTransformFlipHorizontal;
    case 3: return WICBitmapTransformRotate180;
    case 4: return WICBitmapTransformFlipVertical;
    case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
    case 6: return WICBitmapTransformRotate90;
    case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
    case 8: return WICBitmapTransformRotate270;
    default: return WICBitmapTransformRotate0;
    }
}

PictureRead TooLarge(UINT width, UINT height) {
    return Problem("This picture is too large to show", std::format("It has {} x {} pixels, which is {} million. Up to {} million are shown", width, height, uint64_t{width} * height / 1'000'000, kMostPixels / 1'000'000));
}

PictureRead ReadFrame(IWICImagingFactory* factory, IWICBitmapSource* frame, WICBitmapTransformOptions turn) {
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || !width || !height) return Damaged();
    if (uint64_t{width} * height > kMostPixels) return TooLarge(width, height);
    ComPtr<IWICBitmapSource> source = frame;
    if (const UINT longest = std::max(width, height); longest > kLongestSide) {
        ComPtr<IWICBitmapScaler> scaler;
        const auto shorter = [&](UINT side) { return std::max(static_cast<UINT>(uint64_t{side} * kLongestSide / longest), 1u); };
        if (FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(source.Get(), shorter(width), shorter(height), WICBitmapInterpolationModeFant))) return Damaged();
        source = scaler;
    }
    if (turn != WICBitmapTransformRotate0) {
        ComPtr<IWICBitmap> whole; // it is read by columns, and the file only gives rows
        ComPtr<IWICBitmapFlipRotator> turner;
        if (FAILED(factory->CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad, &whole)) || FAILED(factory->CreateBitmapFlipRotator(&turner)) || FAILED(turner->Initialize(whole.Get(), turn))) return Damaged();
        source = turner;
        if (turn & WICBitmapTransformRotate90) std::swap(width, height);
    }
    PictureRead read;
    read.width = static_cast<int>(width), read.height = static_cast<int>(height);
    return TakePixels(factory, source.Get(), read) ? std::move(read) : Damaged();
}

// ─── Pictures that move ─────────────────────────────────────────────────────

/// A number that the file says about itself or about one of its pictures, 0 when it does not.
UINT NumberOf(IWICMetadataQueryReader* metadata, const wchar_t* name) {
    PROPVARIANT value;
    PropVariantInit(&value);
    UINT number = 0;
    if (metadata && SUCCEEDED(metadata->GetMetadataByName(name, &value))) number = value.vt == VT_UI1 ? value.bVal : value.vt == VT_UI2 ? value.uiVal : value.vt == VT_UI4 ? value.ulVal : 0;
    PropVariantClear(&value);
    return number;
}

/// The pictures of a file one after the other, each one whole. Windows gives those of a WebP so, and of a GIF only the part that
/// changes, with what has to happen to that part before the next one.
class Reel {
public:
    /// Finds the size, which can be too large. It takes the memory for the pixels only in Next.
    Reel(IWICImagingFactory* factory, IWICBitmapDecoder* decoder, bool isGif) : m_factory(factory), m_decoder(decoder), m_isGif(isGif) {
        ComPtr<IWICBitmapFrameDecode> first;
        if (FAILED(decoder->GetFrameCount(&m_count)) || !m_count || FAILED(decoder->GetFrame(0, &first)) || FAILED(first->GetSize(&m_width, &m_height))) {
            m_count = 0;
            return;
        }
        m_at = m_count - 1;
        if (!isGif) return;
        ComPtr<IWICMetadataQueryReader> screen, metadata;
        if (FAILED(first->GetMetadataQueryReader(&metadata))) metadata = nullptr;
        if (FAILED(decoder->GetMetadataQueryReader(&screen))) screen = nullptr;
        m_width = std::max(m_width + NumberOf(metadata.Get(), L"/imgdesc/Left"), NumberOf(screen.Get(), L"/logscrdesc/Width"));
        m_height = std::max(m_height + NumberOf(metadata.Get(), L"/imgdesc/Top"), NumberOf(screen.Get(), L"/logscrdesc/Height"));
    }

    bool Next() {
        if (!m_count) return false;
        m_at = (m_at + 1) % m_count;
        if (m_at == 0) m_rgba.assign(size_t{m_width} * m_height * kChannels, 0);
        else TakeAway();
        m_after = After::Stays;
        if (Read()) return true;
        m_count = m_at; // what came before the broken one goes round
        m_at = m_count - 1;
        return Next();
    }

    std::vector<unsigned char>& Rgba() { return m_rgba; }
    UINT Width() const { return m_width; }
    UINT Height() const { return m_height; }
    UINT Moment() const { return m_at; }
    UINT Count() const { return m_count; }
    int Milliseconds() const { return m_milliseconds; }

private:
    /// What happens to the part of a picture before the next one. The numbers are those of the file.
    enum class After { Stays = 1, IsCleared = 2, GoesBack = 3 };

    bool Read() {
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICMetadataQueryReader> metadata;
        ComPtr<IWICFormatConverter> converter;
        UINT width = 0, height = 0;
        if (FAILED(m_decoder->GetFrame(m_at, &frame)) || FAILED(frame->GetSize(&width, &height)) || uint64_t{width} * height > kMostPixels || FAILED(m_factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)))
            return false;
        if (FAILED(frame->GetMetadataQueryReader(&metadata))) metadata = nullptr;
        // A time that is too short to be meant is a tenth of a second, as in the browsers.
        const UINT time = m_isGif ? NumberOf(metadata.Get(), L"/grctlext/Delay") * 10 : NumberOf(metadata.Get(), L"/ANMF/FrameDuration");
        m_milliseconds = time <= 10 ? 100 : static_cast<int>(std::min(time, UINT{INT_MAX}));
        if (!m_isGif) return width == m_width && height == m_height && SUCCEEDED(converter->CopyPixels(nullptr, m_width * kChannels, static_cast<UINT>(m_rgba.size()), m_rgba.data()));

        m_left = std::min(NumberOf(metadata.Get(), L"/imgdesc/Left"), m_width), m_top = std::min(NumberOf(metadata.Get(), L"/imgdesc/Top"), m_height);
        m_partWidth = std::min(width, m_width - m_left), m_partHeight = std::min(height, m_height - m_top);
        if (!m_partWidth || !m_partHeight) return true; // it is outside, so nothing changes
        m_part.resize(size_t{m_partWidth} * m_partHeight * kChannels);
        const WICRect seen{0, 0, static_cast<INT>(m_partWidth), static_cast<INT>(m_partHeight)};
        if (FAILED(converter->CopyPixels(&seen, m_partWidth * kChannels, static_cast<UINT>(m_part.size()), m_part.data()))) return false;
        const UINT after = NumberOf(metadata.Get(), L"/grctlext/Disposal");
        m_after = after == 2 ? After::IsCleared : after == 3 ? After::GoesBack : After::Stays;
        if (m_after == After::GoesBack) m_before.resize(m_part.size());
        for (UINT y = 0; y < m_partHeight; ++y) {
            unsigned char* to = RowOfPart(y);
            const size_t row = size_t{m_partWidth} * kChannels;
            const unsigned char* from = m_part.data() + y * row;
            if (m_after == After::GoesBack) std::memcpy(m_before.data() + y * row, to, row);
            for (size_t x = 0; x < row; x += kChannels)
                if (from[x + 3]) std::memcpy(to + x, from + x, kChannels);
        }
        return true;
    }

    unsigned char* RowOfPart(UINT y) { return m_rgba.data() + (size_t{m_top + y} * m_width + m_left) * kChannels; }

    void TakeAway() {
        if (m_after == After::Stays) return;
        const size_t row = size_t{m_partWidth} * kChannels;
        for (UINT y = 0; y < m_partHeight; ++y) {
            if (m_after == After::GoesBack) std::memcpy(RowOfPart(y), m_before.data() + y * row, row);
            else std::memset(RowOfPart(y), 0, row);
        }
    }

    IWICImagingFactory* m_factory;
    IWICBitmapDecoder* m_decoder;
    bool m_isGif;
    UINT m_width = 0, m_height = 0;
    UINT m_count = 0, m_at = 0;
    int m_milliseconds = 0;
    std::vector<unsigned char> m_rgba;
    /// The part that the picture of now changed, cut at the edge, and what was there before.
    After m_after = After::Stays;
    UINT m_left = 0, m_top = 0, m_partWidth = 0, m_partHeight = 0;
    std::vector<unsigned char> m_part;
    std::vector<unsigned char> m_before;
};

PictureRead ReadMoment(IWICImagingFactory* factory, Reel reel, int moment) {
    if (!reel.Count() || !reel.Width() || !reel.Height()) return Damaged();
    if (uint64_t{reel.Width()} * reel.Height() > kMostPixels) return TooLarge(reel.Width(), reel.Height());
    const int moments = static_cast<int>(std::min(reel.Count(), UINT{INT_MAX}));
    const UINT wanted = static_cast<UINT>(std::clamp(moment, 0, moments - 1));
    if (!reel.Next()) return Damaged();
    while (reel.Moment() < wanted && reel.Moment() + 1 < reel.Count()) reel.Next(); // fewer when one on the way is broken
    PictureRead read;
    if (std::max(reel.Width(), reel.Height()) > kLongestSide) {
        ComPtr<IWICBitmap> whole;
        const UINT row = reel.Width() * kChannels;
        if (FAILED(factory->CreateBitmapFromMemory(reel.Width(), reel.Height(), GUID_WICPixelFormat32bppRGBA, row, static_cast<UINT>(reel.Rgba().size()), reel.Rgba().data(), &whole))) return Damaged();
        read = ReadFrame(factory, whole.Get(), WICBitmapTransformRotate0);
    } else {
        read.width = read.pixels.width = static_cast<int>(reel.Width()), read.height = read.pixels.height = static_cast<int>(reel.Height());
        read.isTransparent = IsTransparent(reel.Rgba());
        read.pixels.rgba = std::move(reel.Rgba());
    }
    read.moments = moments;
    return read;
}

/// Opens the bytes of a file, which have to stay as long as the reader.
HRESULT Open(IWICImagingFactory* factory, const std::vector<unsigned char>& file, ComPtr<IWICBitmapDecoder>& decoder) {
    ComPtr<IWICStream> stream;
    HRESULT done = factory->CreateStream(&stream);
    if (SUCCEEDED(done)) done = stream->InitializeFromMemory(const_cast<BYTE*>(file.data()), static_cast<DWORD>(file.size()));
    return SUCCEEDED(done) ? factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder) : done;
}

bool IsGif(IWICBitmapDecoder* decoder) {
    GUID kind{};
    return SUCCEEDED(decoder->GetContainerFormat(&kind)) && kind == GUID_ContainerFormatGif;
}

bool Moves(IWICBitmapDecoder* decoder) {
    GUID kind{};
    UINT count = 0;
    return SUCCEEDED(decoder->GetContainerFormat(&kind)) && (kind == GUID_ContainerFormatGif || kind == GUID_ContainerFormatWebp) && SUCCEEDED(decoder->GetFrameCount(&count)) && count > 1;
}

bool IsWebp(std::string_view bytes) { return bytes.starts_with("RIFF") && bytes.substr(std::min<size_t>(bytes.size(), 8)).starts_with("WEBP"); }

/// If Windows reads WebP here. Without its extension there is still a reader in name, and what that one says about a good picture
/// is not the same on each Windows, so one of 1 x 1 is tried.
bool ReadsWebp(IWICImagingFactory* factory) {
    static const std::vector<unsigned char> kOne = {'R', 'I', 'F', 'F', 0x1a, 0, 0, 0, 'W', 'E', 'B', 'P', 'V', 'P', '8', 'L', 0x0d, 0, 0, 0, 0x2f, 0, 0, 0, 0x10, 0x07, 0x10, 0x11, 0x11, 0x88, 0x88, 0xfe, 0x07, 0};
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    return SUCCEEDED(Open(factory, kOne, decoder)) && SUCCEEDED(decoder->GetFrame(0, &frame)) && ReadFrame(factory, frame.Get(), WICBitmapTransformRotate0).problem.empty();
}

PictureRead Read(const std::vector<unsigned char>& file, int moment) {
    const std::string_view bytes(reinterpret_cast<const char*>(file.data()), file.size());
    if (file.empty()) return Problem("This file is empty", "There is no picture in it");
    const ComTurn com;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) return Problem("This picture cannot be shown", "Windows does not give its reader of pictures");
    if (const std::string_view root = RootOf(bytes); !root.empty()) return ReadDrawing(factory.Get(), bytes, root);
    if (IsCut(bytes)) return Problem("This picture is not complete", "The end of the file is missing");
    if (IsWebp(bytes) && !ReadsWebp(factory.Get())) return Problem("Windows cannot read WebP here", "It needs the WebP Image Extensions of the Microsoft Store");
    ComPtr<IWICBitmapDecoder> decoder;
    if (const HRESULT opened = Open(factory.Get(), file, decoder); FAILED(opened)) {
        if (opened != WINCODEC_ERR_COMPONENTNOTFOUND && opened != WINCODEC_ERR_UNKNOWNIMAGEFORMAT) return Damaged();
        constexpr std::string_view kStarts[] = {"\x89PNG", "\xff\xd8\xff", "GIF8", "II*", "MM"};
        if (std::ranges::any_of(kStarts, [&](std::string_view start) { return bytes.starts_with(start); })) return Damaged();
        return Problem("This file is not a picture", "Its name says that it is one, but its content is something else");
    }
    if (IsGif(decoder.Get()) || Moves(decoder.Get())) return ReadMoment(factory.Get(), Reel(factory.Get(), decoder.Get(), IsGif(decoder.Get())), moment);
    ComPtr<IWICBitmapFrameDecode> frame;
    return SUCCEEDED(decoder->GetFrame(BestFrame(decoder.Get()), &frame)) ? ReadFrame(factory.Get(), frame.Get(), TurnOf(frame.Get())) : Damaged();
}

} // namespace

bool IsTransparent(const std::vector<unsigned char>& rgba) {
    for (size_t i = kChannels - 1; i < rgba.size(); i += kChannels)
        if (rgba[i] != 255) return true;
    return false;
}

PictureRead ReadPicture(const std::vector<unsigned char>& file, int moment) {
    try {
        return Read(file, moment);
    } catch (const std::bad_alloc&) {
        return Problem("This picture is too large to show", "There is not enough free memory for it");
    }
}

struct PictureReel::State {
    ComTurn com; // the last one to go
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    std::optional<Reel> reel;
};

PictureReel::PictureReel(const std::vector<unsigned char>& file) : m_state(std::make_unique<State>()) {
    State& state = *m_state;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&state.factory))) || FAILED(Open(state.factory.Get(), file, state.decoder)) || !Moves(state.decoder.Get())) return;
    state.reel.emplace(state.factory.Get(), state.decoder.Get(), IsGif(state.decoder.Get()));
    if (uint64_t{state.reel->Width()} * state.reel->Height() > kMostPixels) state.reel.reset();
}

PictureReel::~PictureReel() = default;
bool PictureReel::Next() { return m_state->reel && m_state->reel->Next(); }
const std::vector<unsigned char>& PictureReel::Rgba() const { return m_state->reel->Rgba(); }
int PictureReel::Width() const { return m_state->reel ? static_cast<int>(m_state->reel->Width()) : 0; }
int PictureReel::Height() const { return m_state->reel ? static_cast<int>(m_state->reel->Height()) : 0; }
int PictureReel::Moment() const { return m_state->reel ? static_cast<int>(m_state->reel->Moment()) : 0; }
int PictureReel::Count() const { return m_state->reel ? static_cast<int>(m_state->reel->Count()) : 0; }
int PictureReel::Milliseconds() const { return m_state->reel ? m_state->reel->Milliseconds() : 0; }

std::vector<unsigned char> PngOf(const Pixels& pixels) {
    constexpr UINT kRows = 64;
    const ComTurn com;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    const UINT width = static_cast<UINT>(pixels.width), height = static_cast<UINT>(pixels.height), row = width * kChannels;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder)) || FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, nullptr)) ||
        FAILED(frame->Initialize(nullptr)) || FAILED(frame->SetSize(width, height)) || FAILED(frame->SetPixelFormat(&format)) || format != GUID_WICPixelFormat32bppBGRA)
        return {};
    std::vector<unsigned char> rows;
    for (UINT y = 0; y < height; y += kRows) {
        const UINT count = std::min(kRows, height - y);
        const unsigned char* from = pixels.rgba.data() + size_t{y} * row;
        rows.assign(from, from + size_t{count} * row);
        for (size_t i = 0; i < rows.size(); i += kChannels) std::swap(rows[i], rows[i + 2]);
        if (FAILED(frame->WritePixels(count, row, static_cast<UINT>(rows.size()), rows.data()))) return {};
    }
    STATSTG about{};
    if (FAILED(frame->Commit()) || FAILED(encoder->Commit()) || FAILED(stream->Stat(&about, STATFLAG_NONAME)) || FAILED(stream->Seek({}, STREAM_SEEK_SET, nullptr))) return {};
    std::vector<unsigned char> file(about.cbSize.QuadPart);
    ULONG read = 0;
    if (FAILED(stream->Read(file.data(), static_cast<ULONG>(file.size()), &read)) || read != file.size()) return {};
    return file;
}

} // namespace next
