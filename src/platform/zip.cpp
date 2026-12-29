#include "platform/zip.h"
#include <cstdint>
#include <cstring>
#include <stb_image.h>

namespace next {
namespace {

// Layout of the format: PKWARE APPNOTE 6.3.10, sections 4.3.7 (local header), 4.3.12 (directory) and 4.3.16 (end).
constexpr uint32_t kLocalMark = 0x04034b50, kEntryMark = 0x02014b50, kEndMark = 0x06054b50;
constexpr size_t kLocalSize = 30, kEntrySize = 46, kEndSize = 22;
constexpr uint32_t kStored = 0, kDeflated = 8;

template <typename T>
uint32_t Read(std::string_view bytes, size_t at) {
    T value{};
    if (at + sizeof(T) <= bytes.size()) std::memcpy(&value, bytes.data() + at, sizeof(T));
    return value;
}

struct Entry {
    uint32_t method, packed, size, local;
};

/// The content of one file. Returns false when the entry does not match its data.
bool Unpack(std::string_view bytes, const Entry& entry, std::string& text) {
    if (Read<uint32_t>(bytes, entry.local) != kLocalMark) return false;
    const size_t start = size_t{entry.local} + kLocalSize + Read<uint16_t>(bytes, size_t{entry.local} + 26) + Read<uint16_t>(bytes, size_t{entry.local} + 28);
    if (start + entry.packed > bytes.size()) return false;
    text.resize(entry.size);
    if (entry.method == kStored) return entry.packed == entry.size && bytes.copy(text.data(), entry.size, start) == entry.size;
    if (entry.method != kDeflated) return false;
    return entry.size == 0 || stbi_zlib_decode_noheader_buffer(text.data(), static_cast<int>(entry.size), bytes.data() + start, static_cast<int>(entry.packed)) == static_cast<int>(entry.size);
}

} // namespace

std::map<std::string, std::string> ReadZip(std::string_view bytes, std::string& problem, size_t mostBytes, size_t mostFiles) {
    problem = "This is not a .zip, or it is damaged";
    if (bytes.size() < kEndSize) return {};
    size_t end = bytes.size() - kEndSize;
    while (Read<uint32_t>(bytes, end) != kEndMark)
        if (end-- == 0) return {};

    const size_t count = Read<uint16_t>(bytes, end + 10);
    size_t at = Read<uint32_t>(bytes, end + 16), total = 0;
    std::map<std::string, std::string> files;
    for (size_t i = 0; i < count; ++i) {
        if (Read<uint32_t>(bytes, at) != kEntryMark) return {};
        const Entry entry{Read<uint16_t>(bytes, at + 10), Read<uint32_t>(bytes, at + 20), Read<uint32_t>(bytes, at + 24), Read<uint32_t>(bytes, at + 42)};
        const size_t name = Read<uint16_t>(bytes, at + 28), rest = Read<uint16_t>(bytes, at + 30) + Read<uint16_t>(bytes, at + 32);
        if (at + kEntrySize + name > bytes.size()) return {};
        const std::string path(bytes.substr(at + kEntrySize, name));
        at += kEntrySize + name + rest;
        if (path.ends_with('/')) continue;
        total += entry.size;
        if (total > mostBytes || files.size() >= mostFiles) return problem = "It is too large", std::map<std::string, std::string>{};
        if (!Unpack(bytes, entry, files[path])) return {};
    }
    problem.clear();
    return files;
}

} // namespace next
