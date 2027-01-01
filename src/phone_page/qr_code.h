#pragma once
#include <string_view>
#include <vector>

namespace next {

/// The squares of a QR code, row by row, true for a dark one. Without the light edge that it needs around it.
struct QrCode {
    int size = 0;
    std::vector<bool> dark;
    bool IsDark(int x, int y) const { return dark[static_cast<size_t>(y * size + x)]; }
};

/// The code of a short text, of up to 106 bytes. Empty for a longer one.
QrCode QrCodeOf(std::string_view text);

} // namespace next
