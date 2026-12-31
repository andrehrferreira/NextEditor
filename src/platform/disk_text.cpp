#include "platform/disk_text.h"
#include "platform/files.h"
#include <cstdint>
#include <format>

namespace next {
namespace {

constexpr double kLookEvery = 1;

std::string WithReturns(const std::string& text) {
    std::string result;
    for (const char letter : text) {
        if (letter == '\n') result += '\r';
        result += letter;
    }
    return result;
}

} // namespace

std::string VersionOf(std::string_view text) {
    uint64_t number = 14695981039346656037ull; // FNV-1a, the same on every run
    for (const char letter : text) number = (number ^ static_cast<unsigned char>(letter)) * 1099511628211ull;
    return std::format("{:016x}", number);
}

void DiskText::Open(std::filesystem::path file, bool isText) {
    m_file = std::move(file);
    m_isText = isText;
    std::error_code missing;
    m_time = std::filesystem::last_write_time(m_file, missing);
    m_text = std::make_shared<const std::string>(ReadFile(m_file));
    m_version.clear();
    m_isWarned = m_isOlder = false;
}

const std::string& DiskText::Version() const {
    if (m_version.empty()) m_version = VersionOf(*m_text);
    return m_version;
}

bool DiskText::HasChanged(double now) {
    if (now < m_nextLook) return false;
    m_nextLook = now + kLookEvery;
    std::error_code missing;
    const auto time = std::filesystem::last_write_time(m_file, missing);
    if (missing || time == m_time) return false;
    m_time = time;
    return ReadFile(m_file) != *m_text; // written again with the same text is no change
}

bool DiskText::IsAsRead() const {
    std::error_code missing;
    return !m_isOlder && std::filesystem::exists(m_file, missing) && ReadFile(m_file) == *m_text;
}

std::string DiskText::TextFor(const std::string& text) const { return m_isText && m_text->contains("\r\n") ? WithReturns(text) : text; }

std::string DiskText::Write(std::string text) {
    std::error_code missing;
    if (std::filesystem::exists(m_file, missing)) {
        const std::string there = ReadFile(m_file);
        const bool isOther = m_isOlder || there != *m_text;
        if (isOther && !(m_isWarned && there == m_other)) {
            m_isWarned = true;
            m_other = there;
            return "another program changed it since it was opened. Save again to replace that version";
        }
    }
    if (const std::string problem = WriteWhole(m_file, text); !problem.empty()) return problem;
    m_text = std::make_shared<const std::string>(std::move(text));
    m_version.clear();
    m_time = std::filesystem::last_write_time(m_file, missing);
    m_isWarned = m_isOlder = false;
    return "";
}

} // namespace next
