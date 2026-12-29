#include "platform/gif_linux.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace next {
namespace {

constexpr size_t kHeader = 13;
constexpr unsigned char kExtension = 0x21, kControl = 0xF9, kPicture = 0x2C, kEnd = 0x3B;
constexpr int kMostBits = 12;

size_t ColorsOf(unsigned char flags) { return flags & 0x80 ? size_t{2} << (flags & 7) : 0; }

/// The numbers of 3 to 12 bits that the parts of a picture hold.
class Codes {
public:
    Codes(std::span<const unsigned char> bytes, size_t at) : m_bytes(bytes), m_at(at) {}

    /// -1 at the end.
    int Next(int bits) {
        while (m_count < bits) {
            if (!m_left) {
                if (m_at >= m_bytes.size() || !m_bytes[m_at]) return -1;
                m_left = m_bytes[m_at++];
            }
            if (m_at >= m_bytes.size()) return -1;
            m_held |= uint32_t{m_bytes[m_at++]} << m_count;
            m_count += 8, --m_left;
        }
        const int code = static_cast<int>(m_held & ((1u << bits) - 1));
        m_held >>= bits, m_count -= bits;
        return code;
    }

private:
    std::span<const unsigned char> m_bytes;
    size_t m_at, m_left = 0;
    uint32_t m_held = 0;
    int m_count = 0;
};

} // namespace

GifFile::GifFile(std::span<const unsigned char> bytes) : m_bytes(bytes) {
    if (bytes.size() < kHeader || std::memcmp(bytes.data(), "GIF8", 4) != 0) return;
    const size_t shared = ColorsOf(bytes[10]);
    size_t at = kHeader + shared * 3;
    Frame next;
    while (at < bytes.size() && bytes[at] != kEnd) {
        if (bytes[at] == kExtension) {
            if (at + 8 <= bytes.size() && bytes[at + 1] == kControl) {
                const unsigned char flags = bytes[at + 3];
                next.after = flags >> 2 & 7, next.delay = Number(at + 4), next.clear = flags & 1 ? bytes[at + 6] : -1;
            }
            at = AfterParts(at + 2);
        } else if (bytes[at] == kPicture && at + 10 < bytes.size()) {
            const unsigned char flags = bytes[at + 9];
            const size_t own = ColorsOf(flags);
            next.left = Number(at + 1), next.top = Number(at + 3), next.width = Number(at + 5), next.height = Number(at + 7);
            next.isInterlaced = flags & 0x40;
            next.palette = own ? at + 10 : kHeader, next.colors = own ? own : shared;
            next.data = at + 10 + own * 3;
            if (next.data >= bytes.size()) break;
            m_frames.push_back(next);
            next = {};
            at = AfterParts(m_frames.back().data + 1);
        } else {
            break;
        }
    }
    if (m_frames.empty()) return;
    const Frame& first = m_frames.front();
    m_width = std::max(first.left + first.width, Number(6)), m_height = std::max(first.top + first.height, Number(8));
}

size_t GifFile::AfterParts(size_t at) const {
    while (at < m_bytes.size() && m_bytes[at]) at += size_t{m_bytes[at]} + 1;
    return at + 1;
}

bool GifFile::Read(const Frame& frame, std::vector<unsigned char>& rgba) const {
    // Each word is an earlier one and one more letter, so it is written from its end.
    std::array<uint16_t, 1 << kMostBits> before{};
    std::array<unsigned char, 1 << kMostBits> letter{}, first{};
    std::array<unsigned char, (1 << kMostBits) + 1> word{};
    const int least = m_bytes[frame.data];
    if (least < 1 || least > 8 || !frame.width || !frame.height) return false;
    const int forget = 1 << least, end = forget + 1;
    for (int i = 0; i < forget; ++i) letter[i] = first[i] = static_cast<unsigned char>(i);

    // Only what is seen has a place. A small file can say that its parts are far larger than the picture.
    const uint32_t wide = std::min(frame.width, m_width - std::min(frame.left, m_width)), high = std::min(frame.height, m_height - std::min(frame.top, m_height));
    rgba.assign(size_t{wide} * high * 4, 0);
    uint32_t x = 0, y = 0;
    int turn = 0; // of the four in which an interlaced one comes
    constexpr uint32_t kFrom[] = {0, 4, 2, 1}, kStep[] = {8, 8, 4, 2};
    const auto nextRow = [&] {
        x = 0;
        if (!frame.isInterlaced) return void(++y);
        y += kStep[turn];
        while (y >= frame.height && turn < 3) y = kFrom[++turn];
    };

    Codes codes(m_bytes, frame.data + 1);
    int bits = least + 1, known = end + 1, last = -1;
    bool hasAny = false;
    while (y < frame.height) {
        const int code = codes.Next(bits);
        if (code < 0 || code == end) break;
        if (code == forget) {
            bits = least + 1, known = end + 1, last = -1;
            continue;
        }
        if (code > known || (last < 0 && code >= forget) || (code == known && known >= 1 << kMostBits)) return false;
        if (last >= 0 && known < 1 << kMostBits) {
            before[known] = static_cast<uint16_t>(last), first[known] = first[last];
            letter[known] = code == known ? first[last] : first[code];
            if (++known == 1 << bits && bits < kMostBits) ++bits;
        } else if (code >= known) {
            return false;
        }
        size_t length = 0;
        for (int at = code;; at = before[at]) {
            word[length++] = letter[at];
            if (at < forget) break;
        }
        while (length && y < frame.height) {
            const unsigned char color = word[--length];
            if (x < wide && y < high && color != frame.clear && color < frame.colors && frame.palette + color * size_t{3} + 2 < m_bytes.size()) {
                unsigned char* const to = rgba.data() + (size_t{y} * wide + x) * 4;
                std::memcpy(to, m_bytes.data() + frame.palette + color * size_t{3}, 3);
                to[3] = 255;
            }
            hasAny = true;
            if (++x == frame.width) nextRow();
        }
        last = code;
    }
    return hasAny;
}

} // namespace next
