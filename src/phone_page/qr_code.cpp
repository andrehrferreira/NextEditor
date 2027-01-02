#include "phone_page/qr_code.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>

/// ISO/IEC 18004, only what an address needs: bytes, the lowest correction, versions 1 to 5, which have one block and one small
/// square of alignment, and always the same mask, which every reader takes.
namespace next {
namespace {

/// For each version the bytes of data and of correction.
constexpr std::array<std::pair<int, int>, 5> kVersions = {{{19, 7}, {34, 10}, {55, 15}, {80, 20}, {108, 26}}};
/// Lowest correction and mask 0, with their own correction: 111011111000100.
constexpr unsigned kFormat = 0x77C4;

uint8_t Multiply(uint8_t one, uint8_t other) {
    unsigned product = 0;
    for (int bit = 7; bit >= 0; --bit) product = (product << 1) ^ ((product >> 7) * 0x11D) ^ (((other >> bit) & 1u) * one);
    return static_cast<uint8_t>(product);
}

/// The bytes of correction of Reed and Solomon for the data.
std::vector<uint8_t> CorrectionOf(const std::vector<uint8_t>& data, int count) {
    std::vector<uint8_t> divisor(static_cast<size_t>(count));
    divisor.back() = 1;
    uint8_t root = 1;
    for (int i = 0; i < count; ++i, root = Multiply(root, 2))
        for (size_t j = 0; j < divisor.size(); ++j) divisor[j] = static_cast<uint8_t>(Multiply(divisor[j], root) ^ (j + 1 < divisor.size() ? divisor[j + 1] : 0));
    std::vector<uint8_t> rest(divisor.size());
    for (const uint8_t byte : data) {
        const auto factor = static_cast<uint8_t>(byte ^ rest.front());
        std::ranges::rotate(rest, rest.begin() + 1);
        rest.back() = 0;
        for (size_t i = 0; i < rest.size(); ++i) rest[i] = static_cast<uint8_t>(rest[i] ^ Multiply(divisor[i], factor));
    }
    return rest;
}

/// The text with its head, filled up to the size of the version.
std::vector<uint8_t> DataOf(std::string_view text, size_t size) {
    std::vector<uint8_t> data;
    unsigned carry = 4; // "bytes", in the first half of a byte
    const auto put = [&](uint8_t byte) { data.push_back(static_cast<uint8_t>(carry << 4 | byte >> 4)), carry = byte & 15u; };
    put(static_cast<uint8_t>(text.size()));
    for (const char letter : text) put(static_cast<uint8_t>(letter));
    put(0);
    for (bool isFirst = true; data.size() < size; isFirst = !isFirst) data.push_back(isFirst ? 0xEC : 0x11);
    return data;
}

} // namespace

QrCode QrCodeOf(std::string_view text) {
    const auto fits = std::ranges::find_if(kVersions, [&](const auto& each) { return text.size() + 2 <= static_cast<size_t>(each.first); });
    if (fits == kVersions.end()) return {};
    const int version = static_cast<int>(fits - kVersions.begin()) + 1, size = 17 + 4 * version;
    QrCode code{size, std::vector<bool>(static_cast<size_t>(size * size))};
    std::vector<bool> isFixed(code.dark.size());
    const auto set = [&](int x, int y, bool isDark) {
        if (x < 0 || y < 0 || x >= size || y >= size) return;
        code.dark[static_cast<size_t>(y * size + x)] = isDark, isFixed[static_cast<size_t>(y * size + x)] = true;
    };
    // The lines that count the squares, the three corners with their edge, and the small square
    for (int i = 0; i < size; ++i) set(6, i, i % 2 == 0), set(i, 6, i % 2 == 0);
    for (const auto& [x, y] : {std::pair(3, 3), std::pair(size - 4, 3), std::pair(3, size - 4)})
        for (int dy = -4; dy <= 4; ++dy)
            for (int dx = -4; dx <= 4; ++dx)
                if (const int far = std::max(std::abs(dx), std::abs(dy)); true) set(x + dx, y + dy, far != 2 && far != 4);
    if (version > 1)
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) set(size - 7 + dx, size - 7 + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
    // How it is written, two times
    for (int i = 0; i < 15; ++i) {
        const bool bit = kFormat >> i & 1;
        if (i < 6) set(8, i, bit);
        else if (i < 8) set(8, i + 1, bit);
        else if (i == 8) set(7, 8, bit);
        else set(14 - i, 8, bit);
        if (i < 8) set(size - 1 - i, 8, bit);
        else set(8, size - 15 + i, bit);
    }
    set(8, size - 8, true);
    // The bits, in pairs of columns from the right, up and down
    std::vector<uint8_t> bytes = DataOf(text, static_cast<size_t>(fits->first));
    std::ranges::copy(CorrectionOf(bytes, fits->second), std::back_inserter(bytes));
    size_t next = 0;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int step = 0; step < size; ++step)
            for (const int x : {right, right - 1}) {
                const int y = (right + 1) % 4 < 2 ? size - 1 - step : step;
                const auto place = static_cast<size_t>(y * size + x);
                if (isFixed[place]) continue;
                const bool bit = next < bytes.size() * 8 && (bytes[next / 8] >> (7 - next % 8) & 1);
                code.dark[place] = bit != ((x + y) % 2 == 0);
                ++next;
            }
    }
    return code;
}

} // namespace next
