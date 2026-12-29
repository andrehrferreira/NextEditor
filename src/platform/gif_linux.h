#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace next {

/// Which pictures a GIF has and where they are, without their pixels, so that one of many pictures needs the memory of one.
/// @ref https://www.w3.org/Graphics/GIF/spec-gif89a.txt
class GifFile {
public:
    struct Frame {
        uint32_t left = 0, top = 0, width = 0, height = 0;
        /// In hundredths of a second.
        uint32_t delay = 0;
        /// What happens to it before the next one, as the number of the file.
        int after = 0;
        /// The color that is seen through, -1 for none.
        int clear = -1;
        bool isInterlaced = false;
        size_t palette = 0, colors = 0;
        /// Where its pixels begin.
        size_t data = 0;
    };

    /// The bytes have to stay as long as this lives.
    explicit GifFile(std::span<const unsigned char> bytes);

    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }
    const std::vector<Frame>& Frames() const { return m_frames; }
    /// Rows of RGBA of one picture alone, as far as it is inside of the whole. What the file does not have any more stays clear. False when it is broken.
    bool Read(const Frame& frame, std::vector<unsigned char>& rgba) const;

private:
    uint32_t Number(size_t at) const { return at + 1 < m_bytes.size() ? m_bytes[at] | uint32_t{m_bytes[at + 1]} << 8 : 0; }
    /// Goes over parts of up to 255 bytes, which an empty one ends.
    size_t AfterParts(size_t at) const;

    std::span<const unsigned char> m_bytes;
    uint32_t m_width = 0, m_height = 0;
    std::vector<Frame> m_frames;
};

} // namespace next
