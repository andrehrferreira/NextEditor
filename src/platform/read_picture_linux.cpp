#include "platform/read_picture.h"
#include "platform/gif_linux.h"
#include "platform/ico_linux.h"
#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstring>
#include <format>
#include <new>
#include <optional>
#include <stb_image.h>
#include <stb_image_resize2.h>
#include <stb_image_write.h>
#include <string_view>

// Windows has a reader for all kinds of pictures. Here stb reads PNG, JPEG and BMP, the editor itself reads GIF and ICO, and the
// others say that they are not shown.

namespace next {
namespace {

constexpr int kChannels = 4;
/// The same limits as on Windows.
constexpr uint64_t kMostPixels = 100'000'000;
constexpr int kLongestSide = 16384;
constexpr std::string_view kPng = "\x89PNG\r\n\x1a\n", kJpeg = "\xff\xd8\xff", kIco{"\0\0\1\0", 4}, kTiffs[] = {{"II*\0", 4}, {"MM\0*", 4}};

PictureRead Problem(std::string problem, std::string detail) {
    PictureRead read;
    read.problem = std::move(problem), read.detail = std::move(detail);
    return read;
}

PictureRead Damaged() { return Problem("This picture is damaged", "A part of the file is missing or broken"); }

PictureRead NotYet(std::string_view kind, std::string detail) { return Problem(std::format("{} is not shown on Linux yet", kind), std::move(detail)); }

PictureRead TooLarge(uint64_t width, uint64_t height) {
    return Problem("This picture is too large to show", std::format("It has {} x {} pixels, which is {} million. Up to {} million are shown", width, height, width * height / 1'000'000, kMostPixels / 1'000'000));
}

uint32_t NumberAt(std::string_view bytes, size_t at, int count, bool startsLarge) {
    uint32_t number = 0;
    for (int i = 0; i < count; ++i) number = number << 8 | static_cast<unsigned char>(bytes[at + static_cast<size_t>(startsLarge ? i : count - 1 - i)]);
    return number;
}

/// The end of the file is missing.
bool IsCut(std::string_view bytes) {
    if (bytes.starts_with(kJpeg)) return bytes.rfind("\xff\xd9") == std::string_view::npos;
    if (!bytes.starts_with(kPng)) return false;
    // Each part is its length, four letters, the content and a sum of four bytes. The last one is IEND.
    for (uint64_t at = kPng.size(); at + 12 <= bytes.size(); at += uint64_t{NumberAt(bytes, at, 4, true)} + 12)
        if (bytes.substr(at + 4, 4) == "IEND") return false;
    return true;
}

/// How a camera was held, as the file says it: 1 to 8, and 1 for as it is.
/// @ref https://www.cipa.jp/std/documents/e/DC-008-2012_E.pdf
int TurnOf(std::string_view bytes) {
    constexpr std::string_view kExif{"Exif\0\0", 6};
    constexpr uint32_t kOrientation = 0x112;
    if (!bytes.starts_with(kJpeg)) return 1;
    for (size_t at = 2; at + 4 <= bytes.size() && bytes[at] == '\xff';) {
        const auto mark = static_cast<unsigned char>(bytes[at + 1]);
        const size_t length = NumberAt(bytes, at + 2, 2, true);
        if (mark == 0xDA || length < 2) return 1; // the pixels begin
        std::string_view part = bytes.substr(at + 4, length - 2);
        at += 2 + length;
        if (mark != 0xE1 || !part.starts_with(kExif)) continue;
        part.remove_prefix(kExif.size());
        if (part.size() < 8) return 1;
        const bool startsLarge = part.starts_with("MM");
        const size_t first = NumberAt(part, 4, 4, startsLarge);
        if (first + 2 > part.size()) return 1;
        const size_t count = NumberAt(part, first, 2, startsLarge);
        for (size_t i = 0; i < count && first + 2 + (i + 1) * 12 <= part.size(); ++i) {
            const size_t entry = first + 2 + i * 12;
            if (NumberAt(part, entry, 2, startsLarge) != kOrientation) continue;
            const uint32_t turn = NumberAt(part, entry + 8, 2, startsLarge);
            return turn >= 1 && turn <= 8 ? static_cast<int>(turn) : 1;
        }
        return 1;
    }
    return 1;
}

Pixels Turned(const Pixels& from, int turn) {
    const bool isOnItsSide = turn >= 5;
    Pixels to{isOnItsSide ? from.height : from.width, isOnItsSide ? from.width : from.height, std::vector<unsigned char>(from.rgba.size())};
    const int right = from.width - 1, bottom = from.height - 1;
    unsigned char* at = to.rgba.data();
    for (int y = 0; y < to.height; ++y) {
        for (int x = 0; x < to.width; ++x, at += kChannels) {
            const int along = isOnItsSide ? y : x, down = isOnItsSide ? x : y;
            const int column = turn == 2 || turn == 3 || turn == 7 || turn == 8 ? right - along : along;
            const int row = turn == 3 || turn == 4 || turn == 6 || turn == 7 ? bottom - down : down;
            std::memcpy(at, from.rgba.data() + (static_cast<size_t>(row) * from.width + column) * kChannels, kChannels);
        }
    }
    return to;
}

/// What is shown of these pixels, which are fewer when a side is too long for the card.
PictureRead Shown(Pixels pixels) {
    PictureRead read;
    read.width = pixels.width, read.height = pixels.height;
    if (const int longest = std::max(pixels.width, pixels.height); longest > kLongestSide) {
        const auto shorter = [&](int side) { return std::max(static_cast<int>(int64_t{side} * kLongestSide / longest), 1); };
        Pixels small{shorter(pixels.width), shorter(pixels.height), {}};
        small.rgba.resize(size_t{1} * small.width * small.height * kChannels);
        if (!stbir_resize_uint8_srgb(pixels.rgba.data(), pixels.width, pixels.height, 0, small.rgba.data(), small.width, small.height, 0, STBIR_RGBA)) return Damaged();
        pixels = std::move(small);
    }
    read.isTransparent = IsTransparent(pixels.rgba);
    read.pixels = std::move(pixels);
    return read;
}

/// The pictures of a GIF one after the other, each one whole. The file has only the part that changes, with what has to happen to
/// that part before the next one.
class Reel {
public:
    /// It takes the memory for the pixels only in Next.
    explicit Reel(std::span<const unsigned char> bytes) : m_gif(bytes), m_count(m_gif.Frames().size()), m_at(m_count - 1) {}

    bool Next() {
        if (!m_count) return false;
        m_at = (m_at + 1) % m_count;
        if (m_at == 0) m_rgba.assign(size_t{Width()} * Height() * kChannels, 0);
        else TakeAway();
        m_after = After::Stays;
        if (Read()) return true;
        m_count = m_at; // what came before the broken one goes round
        m_at = m_count - 1;
        return Next();
    }

    std::vector<unsigned char>& Rgba() { return m_rgba; }
    uint32_t Width() const { return m_gif.Width(); }
    uint32_t Height() const { return m_gif.Height(); }
    size_t Moment() const { return m_at; }
    size_t Count() const { return m_count; }
    int Milliseconds() const { return m_milliseconds; }
    bool IsTooLarge() const { return uint64_t{Width()} * Height() > kMostPixels; }

private:
    /// What happens to the part of a picture before the next one. The numbers are those of the file.
    enum class After { Stays = 1, IsCleared = 2, GoesBack = 3 };

    bool Read() {
        const GifFile::Frame& frame = m_gif.Frames()[m_at];
        // Many parts that are far larger than the picture would take the memory and the processor for nothing that is seen.
        if (frame.width > Width() || frame.height > Height() || !m_gif.Read(frame, m_part)) return false;
        // A time that is too short to be meant is a tenth of a second, as in the browsers.
        const int time = static_cast<int>(frame.delay) * 10;
        m_milliseconds = time <= 10 ? 100 : time;
        m_left = std::min(frame.left, Width()), m_top = std::min(frame.top, Height());
        m_partWidth = std::min(frame.width, Width() - m_left), m_partHeight = std::min(frame.height, Height() - m_top);
        if (!m_partWidth || !m_partHeight) return true; // it is outside, so nothing changes
        m_after = frame.after == 2 ? After::IsCleared : frame.after == 3 ? After::GoesBack : After::Stays;
        const size_t row = size_t{m_partWidth} * kChannels;
        if (m_after == After::GoesBack) m_before.resize(row * m_partHeight);
        for (uint32_t y = 0; y < m_partHeight; ++y) {
            unsigned char* const to = RowOfPart(y);
            const unsigned char* const from = m_part.data() + size_t{y} * frame.width * kChannels;
            if (m_after == After::GoesBack) std::memcpy(m_before.data() + y * row, to, row);
            for (size_t x = 0; x < row; x += kChannels)
                if (from[x + 3]) std::memcpy(to + x, from + x, kChannels);
        }
        return true;
    }

    unsigned char* RowOfPart(uint32_t y) { return m_rgba.data() + ((size_t{m_top} + y) * Width() + m_left) * kChannels; }

    void TakeAway() {
        if (m_after == After::Stays) return;
        const size_t row = size_t{m_partWidth} * kChannels;
        for (uint32_t y = 0; y < m_partHeight; ++y) {
            if (m_after == After::GoesBack) std::memcpy(RowOfPart(y), m_before.data() + y * row, row);
            else std::memset(RowOfPart(y), 0, row);
        }
    }

    GifFile m_gif;
    size_t m_count, m_at;
    int m_milliseconds = 0;
    std::vector<unsigned char> m_rgba;
    /// The part that the picture of now changed, cut at the edge, and what was there before.
    After m_after = After::Stays;
    uint32_t m_left = 0, m_top = 0, m_partWidth = 0, m_partHeight = 0;
    std::vector<unsigned char> m_part;
    std::vector<unsigned char> m_before;
};

PictureRead ReadMoment(Reel reel, int moment) {
    if (!reel.Count() || !reel.Width() || !reel.Height()) return Damaged();
    if (reel.IsTooLarge()) return TooLarge(reel.Width(), reel.Height());
    const int moments = static_cast<int>(std::min<size_t>(reel.Count(), INT_MAX));
    const auto wanted = static_cast<size_t>(std::clamp(moment, 0, moments - 1));
    if (!reel.Next()) return Damaged();
    while (reel.Moment() < wanted && reel.Moment() + 1 < reel.Count()) reel.Next(); // fewer when one on the way is broken
    PictureRead read = Shown({static_cast<int>(reel.Width()), static_cast<int>(reel.Height()), std::move(reel.Rgba())});
    read.moments = moments;
    return read;
}

PictureRead ReadStill(std::string_view bytes) {
    const auto* const data = reinterpret_cast<const unsigned char*>(bytes.data());
    const int size = static_cast<int>(bytes.size());
    int width = 0, height = 0;
    if (!stbi_info_from_memory(data, size, &width, &height, nullptr) || width <= 0 || height <= 0) return Damaged();
    if (static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > kMostPixels) return TooLarge(static_cast<uint64_t>(width), static_cast<uint64_t>(height));
    const std::unique_ptr<unsigned char, void (*)(void*)> loaded(stbi_load_from_memory(data, size, &width, &height, nullptr, kChannels), stbi_image_free);
    if (!loaded) return Damaged();
    Pixels pixels{width, height, {loaded.get(), loaded.get() + static_cast<size_t>(width) * static_cast<size_t>(height) * kChannels}};
    const int turn = TurnOf(bytes);
    return Shown(turn == 1 ? std::move(pixels) : Turned(pixels, turn));
}

bool IsDrawing(std::string_view bytes) { return !bytes.substr(0, 1024).contains('\0') && bytes.contains("<svg"); }

PictureRead Read(const std::vector<unsigned char>& file, int moment) {
    const std::string_view bytes(reinterpret_cast<const char*>(file.data()), file.size());
    if (bytes.empty()) return Problem("This file is empty", "There is no picture in it");
    if (bytes.size() > INT_MAX) return Problem("This picture is too large to show", "Its file has more than 2 GB");
    if (IsDrawing(bytes)) return NotYet("SVG", "Its text opens with the same keys that show a preview");
    if (IsCut(bytes)) return Problem("This picture is not complete", "The end of the file is missing");
    if (bytes.starts_with("RIFF") && bytes.substr(std::min<size_t>(bytes.size(), 8)).starts_with("WEBP")) return NotYet("WebP", "PNG, JPEG, GIF, BMP and ICO are");
    if (std::ranges::any_of(kTiffs, [&](std::string_view start) { return bytes.starts_with(start); })) return NotYet("TIFF", "PNG, JPEG, GIF, BMP and ICO are");
    if (bytes.starts_with("GIF8")) return ReadMoment(Reel(file), moment);
    if (bytes.starts_with(kIco)) {
        Pixels icon = ReadIcoBytes(bytes);
        return icon.rgba.empty() ? Damaged() : Shown(std::move(icon));
    }
    if (bytes.starts_with(kPng.substr(0, 4)) || bytes.starts_with(kJpeg) || bytes.starts_with("BM")) return ReadStill(bytes);
    return Problem("This file is not a picture", "Its name says that it is one, but its content is something else");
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
    std::optional<Reel> reel;
};

PictureReel::PictureReel(const std::vector<unsigned char>& file) : m_state(std::make_unique<State>()) {
    m_state->reel.emplace(file);
    if (m_state->reel->Count() < 2 || m_state->reel->IsTooLarge()) m_state->reel.reset();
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
    std::vector<unsigned char> file;
    const auto add = [](void* to, void* data, int size) {
        const auto* const bytes = static_cast<const unsigned char*>(data);
        static_cast<std::vector<unsigned char>*>(to)->insert(static_cast<std::vector<unsigned char>*>(to)->end(), bytes, bytes + size);
    };
    return stbi_write_png_to_func(add, &file, pixels.width, pixels.height, kChannels, pixels.rgba.data(), pixels.width * kChannels) ? file : std::vector<unsigned char>();
}

} // namespace next
