#if !defined(_WIN32)

#include "platform/clipboard.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

namespace next {
namespace {

std::mutex g_mutex;
bool g_apart = false;
std::chrono::steady_clock::time_point g_heldUntil{};
std::vector<std::filesystem::path> g_files;
bool g_isCut = false;
std::vector<unsigned char> g_picture;
std::atomic<unsigned long> g_version = 1;

bool IsHeld() {
    return std::chrono::steady_clock::now() < g_heldUntil;
}

} // namespace

std::vector<std::filesystem::path> ClipboardFiles() {
    std::lock_guard lock(g_mutex);
    if (IsHeld()) return {};
    return g_files;
}

std::optional<FilesToPaste> TakeFiles() {
    std::lock_guard lock(g_mutex);
    if (IsHeld()) return std::nullopt;
    FilesToPaste out{g_files, g_isCut};
    if (g_isCut) {
        g_files.clear();
        g_isCut = false;
    }
    return out;
}

bool GiveFiles(const std::vector<std::filesystem::path>& files, bool isCut, void* /*window*/) {
    std::lock_guard lock(g_mutex);
    if (IsHeld()) return false;
    g_files = files;
    g_isCut = isCut;
    ++g_version;
    return true;
}

bool GiveSecret(const std::string& token, void* /*window*/) {
    {
        std::lock_guard lock(g_mutex);
        if (IsHeld()) return false;
        if (g_apart) {
            ++g_version;
            return true;
        }
    }
    const bool ok = SDL_SetClipboardText(token.c_str());
    if (ok) ++g_version;
    return ok;
}

unsigned long ClipboardVersion() {
    return g_version.load();
}

std::vector<unsigned char> ClipboardPicture() {
    std::lock_guard lock(g_mutex);
    if (IsHeld()) return {};
    return g_picture;
}

PictureToCopy::PictureToCopy(const std::vector<unsigned char>& rgba, int width, int height, const std::vector<unsigned char>& png) {
    if (width <= 0 || height <= 0 || rgba.empty()) return;
    if (!png.empty()) {
        auto* buf = new std::vector<unsigned char>(png);
        m_png.reset(buf);
    }
    auto* bmp = new std::vector<unsigned char>(rgba);
    m_bitmap.reset(bmp);
}

void PictureToCopy::Free::operator()(void* memory) const {
    delete static_cast<std::vector<unsigned char>*>(memory);
}

bool PictureToCopy::Give(void* /*window*/) {
    std::lock_guard lock(g_mutex);
    if (IsHeld()) return false;
    if (m_png) g_picture = *static_cast<std::vector<unsigned char>*>(m_png.get());
    else if (m_bitmap) g_picture = *static_cast<std::vector<unsigned char>*>(m_bitmap.get());
    ++g_version;
    return true;
}

void KeepClipboardApart() {
    std::lock_guard lock(g_mutex);
    g_apart = true;
}

void HoldClipboard(int milliseconds) {
    std::lock_guard lock(g_mutex);
    g_heldUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
}

} // namespace next

#endif
