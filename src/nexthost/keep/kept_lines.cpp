#include "nexthost/keep/kept_lines.h"
#include <algorithm>
#include <windows.h>

namespace next::keep {
namespace {

constexpr size_t kMostAtOnce = 1 << 30;

/// Writes or reads all of these bytes, from this place of the file on.
template <typename Work>
bool All(Work work, uint64_t place, size_t size) {
    for (size_t done = 0; done < size;) {
        OVERLAPPED at{};
        at.Offset = static_cast<DWORD>(place + done), at.OffsetHigh = static_cast<DWORD>((place + done) >> 32);
        DWORD moved = 0;
        if (!work(done, static_cast<DWORD>(std::min(size - done, kMostAtOnce)), &moved, &at) || !moved) return false;
        done += moved;
    }
    return true;
}

} // namespace

KeptLines::KeptLines(const std::filesystem::path& file) {
    // Temporary: Windows keeps it in memory for as long as there is room.
    m_file = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (m_file == INVALID_HANDLE_VALUE) m_file = nullptr;
}

KeptLines::~KeptLines() {
    if (m_file) CloseHandle(m_file);
}

void KeptLines::Add(std::string_view line) {
    const bool isWritten = m_file && All([&](size_t from, DWORD size, DWORD* moved, OVERLAPPED* at) { return WriteFile(m_file, line.data() + from, size, moved, at); }, m_end, line.size());
    m_lines.push_back({m_end, line.size(), isWritten ? std::string() : std::string(line)});
    if (isWritten) m_end += line.size();
}

std::string KeptLines::Read(uint64_t number) const {
    const Line& line = m_lines[number - m_first];
    if (!line.text.empty() || !line.size) return line.text;
    std::string text(line.size, '\0');
    // What was written can be read, unless the disk itself fails.
    All([&](size_t from, DWORD size, DWORD* moved, OVERLAPPED* at) { return ReadFile(m_file, text.data() + from, size, moved, at); }, line.from, line.size);
    return text;
}

void KeptLines::Forget(uint64_t number) {
    for (; !m_lines.empty() && m_first <= number; ++m_first) m_lines.pop_front();
    if (!m_lines.empty() || !m_end) return;
    m_end = 0;
    FILE_END_OF_FILE_INFO size{};
    SetFileInformationByHandle(m_file, FileEndOfFileInfo, &size, sizeof size);
}

} // namespace next::keep
