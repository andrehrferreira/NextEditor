#include "platform/clipboard.h"
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>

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
    std::vector<unsigned char> files;
    bool isCut = false;
    unsigned long version = 1;
    /// Until then it answers as if another program had it.
    std::chrono::steady_clock::time_point heldUntil;

    bool IsHeld() const { return std::chrono::steady_clock::now() < heldUntil; }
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

struct FreeMemory {
    void operator()(void* memory) const { GlobalFree(memory); }
};
using GlobalMemory = std::unique_ptr<void, FreeMemory>;

GlobalMemory MemoryOf(const void* bytes, size_t size) {
    GlobalMemory memory(GlobalAlloc(GMEM_MOVEABLE, size));
    void* to = memory ? GlobalLock(memory.get()) : nullptr;
    if (!to) return {};
    std::memcpy(to, bytes, size);
    GlobalUnlock(memory.get());
    return memory;
}

/// A list of files as the Explorer gives it: a header, then each path with a zero at its end, and one more zero.
std::vector<unsigned char> DropOf(const std::vector<std::filesystem::path>& files) {
    std::wstring names;
    for (const std::filesystem::path& file : files) names += std::filesystem::path(file).make_preferred().wstring() + L'\0';
    names += L'\0';
    DROPFILES header{};
    header.pFiles = sizeof header;
    header.fWide = TRUE;
    std::vector<unsigned char> bytes(sizeof header + names.size() * sizeof(wchar_t));
    std::memcpy(bytes.data(), &header, sizeof header);
    std::memcpy(bytes.data() + sizeof header, names.data(), names.size() * sizeof(wchar_t));
    return bytes;
}

UINT EffectFormat() {
    static const UINT format = RegisterClipboardFormatW(L"Preferred DropEffect");
    return format;
}

std::vector<std::filesystem::path> FilesOf(HDROP drop) {
    std::vector<std::filesystem::path> files;
    for (UINT i = 0, count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0); i < count; ++i) {
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size()) + 1);
        files.emplace_back(std::move(path));
    }
    return files;
}

/// For who has locked it.
std::vector<std::filesystem::path> OwnFiles() {
    if (Own().files.empty()) return {};
    const GlobalMemory memory = MemoryOf(Own().files.data(), Own().files.size());
    return memory ? FilesOf(static_cast<HDROP>(memory.get())) : std::vector<std::filesystem::path>();
}

} // namespace

std::vector<std::filesystem::path> ClipboardFiles() {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        return OwnFiles();
    }
    if (!IsClipboardFormatAvailable(CF_HDROP)) return {};
    const OpenedClipboard clipboard;
    const auto drop = clipboard.isOpen ? static_cast<HDROP>(GetClipboardData(CF_HDROP)) : nullptr;
    return drop ? FilesOf(drop) : std::vector<std::filesystem::path>();
}

std::optional<FilesToPaste> TakeFiles() {
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        if (Own().IsHeld()) return std::nullopt;
        FilesToPaste taken{OwnFiles(), Own().isCut};
        if (taken.isCut) Own().files.clear(), Own().isCut = false, ++Own().version;
        return taken;
    }
    if (!IsClipboardFormatAvailable(CF_HDROP)) return FilesToPaste();
    const OpenedClipboard clipboard;
    const auto drop = clipboard.isOpen ? static_cast<HDROP>(GetClipboardData(CF_HDROP)) : nullptr;
    if (!drop) return std::nullopt;
    FilesToPaste taken{FilesOf(drop), false};
    DWORD effect = 0;
    if (const std::vector<unsigned char> bytes = BytesOf(GetClipboardData(EffectFormat())); bytes.size() >= sizeof effect) std::memcpy(&effect, bytes.data(), sizeof effect);
    taken.isCut = (effect & DROPEFFECT_MOVE) && !(effect & DROPEFFECT_COPY);
    if (taken.isCut && !EmptyClipboard()) return std::nullopt;
    return taken;
}

bool GiveFiles(const std::vector<std::filesystem::path>& files, bool isCut, void* window) {
    const std::vector<unsigned char> list = DropOf(files);
    if (Own().isUsed) {
        const std::scoped_lock lock(Own().mutex);
        if (Own().IsHeld()) return false;
        Own().files = list, Own().isCut = isCut, ++Own().version;
        Own().png.clear(), Own().bitmap.clear();
        return true;
    }
    const DWORD effect = isCut ? DROPEFFECT_MOVE : DROPEFFECT_COPY | DROPEFFECT_LINK;
    GlobalMemory drop = MemoryOf(list.data(), list.size()), how = MemoryOf(&effect, sizeof effect);
    if (!drop || !how) return false;
    const OpenedClipboard clipboard(static_cast<HWND>(window));
    if (!clipboard.isOpen || !EmptyClipboard()) return false;
    // Windows has the memory of what it took. The effect goes first: without it a cut would be pasted as a copy.
    const auto give = [](UINT format, GlobalMemory& memory) { return SetClipboardData(format, memory.get()) && memory.release(); };
    return give(EffectFormat(), how) && give(CF_HDROP, drop);
}

unsigned long ClipboardVersion() {
    if (!Own().isUsed) return GetClipboardSequenceNumber();
    const std::scoped_lock lock(Own().mutex);
    return Own().version;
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
        Own().files.clear(), Own().isCut = false, ++Own().version;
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

void HoldClipboard(int milliseconds) {
    const std::scoped_lock lock(Own().mutex);
    Own().heldUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
}

} // namespace next
