#include "platform/clipboard.h"
#include <atomic>
#include <cstring>
#include <mutex>
#include <windows.h>

#include <shellapi.h>

namespace next {
namespace {

constexpr size_t kChannels = 4;

/// The clipboard while this lives. Another program can have it, and then nothing is there.
struct OpenedClipboard {
    explicit OpenedClipboard(HWND owner = nullptr) : isOpen(OpenClipboard(owner)) {}
    ~OpenedClipboard() {
        if (isOpen) CloseClipboard();
    }
    OpenedClipboard(const OpenedClipboard&) = delete;
    OpenedClipboard& operator=(const OpenedClipboard&) = delete;
    bool isOpen;
};

/// What a hidden editor copied, instead of the clipboard.
struct OwnClipboard {
    std::atomic<bool> isUsed = false;
    std::mutex mutex;
    std::vector<unsigned char> png;
    std::vector<unsigned char> bitmap;
};

OwnClipboard& Own() {
    static OwnClipboard own;
    return own;
}

UINT PngFormat() {
    static const UINT format = RegisterClipboardFormatW(L"PNG");
    return format;
}

std::vector<unsigned char> BytesOf(HANDLE data) {
    const void* bytes = data ? GlobalLock(data) : nullptr;
    if (!bytes) return {};
    std::vector<unsigned char> copy(GlobalSize(data));
    std::memcpy(copy.data(), bytes, copy.size());
    GlobalUnlock(data);
    return copy;
}

/// The file of a bitmap of the clipboard, which has all of it but the first 14 bytes.
std::vector<unsigned char> BmpOf(std::vector<unsigned char> picture) {
    if (picture.size() < sizeof(BITMAPINFOHEADER)) return {};
    BITMAPINFOHEADER header;
    std::memcpy(&header, picture.data(), sizeof header);
    const DWORD colors = header.biClrUsed ? header.biClrUsed : header.biBitCount <= 8 ? 1u << header.biBitCount : 0;
    const DWORD masks = header.biCompression == BI_BITFIELDS && header.biSize == sizeof(BITMAPINFOHEADER) ? 12 : 0;
    BITMAPFILEHEADER start{};
    start.bfType = 0x4D42;
    start.bfSize = static_cast<DWORD>(sizeof start + picture.size());
    start.bfOffBits = static_cast<DWORD>(sizeof start + header.biSize + masks + colors * sizeof(RGBQUAD));
    const auto* bytes = reinterpret_cast<const unsigned char*>(&start);
    picture.insert(picture.begin(), bytes, bytes + sizeof start);
    return picture;
}

/// How Windows has a picture with transparency: the lowest row first, and blue before red.
void WriteBitmap(unsigned char* to, const std::vector<unsigned char>& rgba, int width, int height) {
    BITMAPV5HEADER header{};
    header.bV5Size = sizeof header;
    header.bV5Width = width, header.bV5Height = height;
    header.bV5Planes = 1, header.bV5BitCount = 32, header.bV5Compression = BI_BITFIELDS;
    header.bV5SizeImage = static_cast<DWORD>(rgba.size());
    header.bV5RedMask = 0x00FF0000, header.bV5GreenMask = 0x0000FF00, header.bV5BlueMask = 0x000000FF, header.bV5AlphaMask = 0xFF000000;
    header.bV5CSType = LCS_sRGB, header.bV5Intent = LCS_GM_IMAGES;
    std::memcpy(to, &header, sizeof header);
    to += sizeof header;
    const size_t row = static_cast<size_t>(width) * kChannels;
    for (size_t y = static_cast<size_t>(height); y-- > 0;) {
        const unsigned char* from = rgba.data() + y * row;
        for (size_t x = 0; x < row; x += kChannels, to += kChannels) to[0] = from[x + 2], to[1] = from[x + 1], to[2] = from[x], to[3] = from[x + 3];
    }
}

} // namespace

std::vector<std::filesystem::path> ClipboardFiles() {
    std::vector<std::filesystem::path> files;
    if (Own().isUsed || !IsClipboardFormatAvailable(CF_HDROP)) return files;
    const OpenedClipboard clipboard;
    const auto drop = clipboard.isOpen ? static_cast<HDROP>(GetClipboardData(CF_HDROP)) : nullptr;
    if (!drop) return files;
    for (UINT i = 0, count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0); i < count; ++i) {
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()) + 1);
        files.emplace_back(std::move(path));
    }
    return files;
}

std::vector<unsigned char> ClipboardPicture() {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        return Own().png.empty() ? BmpOf(Own().bitmap) : Own().png;
    }
    if (!IsClipboardFormatAvailable(PngFormat()) && !IsClipboardFormatAvailable(CF_DIB)) return {};
    const OpenedClipboard clipboard;
    if (!clipboard.isOpen) return {};
    if (std::vector<unsigned char> file = BytesOf(GetClipboardData(PngFormat())); !file.empty()) return file;
    return BmpOf(BytesOf(GetClipboardData(CF_DIB)));
}

void PictureToCopy::Free::operator()(void* memory) const { GlobalFree(memory); }

PictureToCopy::PictureToCopy(const std::vector<unsigned char>& rgba, int width, int height, const std::vector<unsigned char>& png) {
    if (width <= 0 || height <= 0 || rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * kChannels) return;
    const auto take = [](size_t size, auto write) {
        Memory memory(GlobalAlloc(GMEM_MOVEABLE, size));
        void* bytes = memory ? GlobalLock(memory.get()) : nullptr;
        if (!bytes) return Memory();
        write(static_cast<unsigned char*>(bytes));
        GlobalUnlock(memory.get());
        return memory;
    };
    m_bitmap = take(sizeof(BITMAPV5HEADER) + rgba.size(), [&](unsigned char* to) { WriteBitmap(to, rgba, width, height); });
    if (!png.empty()) m_png = take(png.size(), [&](unsigned char* to) { std::memcpy(to, png.data(), png.size()); });
}

bool PictureToCopy::Give(void* window) {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        Own().png = BytesOf(m_png.get()), Own().bitmap = BytesOf(m_bitmap.get());
        return true;
    }
    const OpenedClipboard clipboard(static_cast<HWND>(window));
    if (!clipboard.isOpen || !EmptyClipboard()) return false;
    // Windows has the memory of what it took. The first one is the one that most programs take.
    const auto give = [](UINT format, Memory& memory) { return SetClipboardData(format, memory.get()) && memory.release(); };
    if (m_png) give(PngFormat(), m_png);
    return give(CF_DIBV5, m_bitmap);
}

void KeepClipboardApart() { Own().isUsed = true; }

} // namespace next
