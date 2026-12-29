#pragma once
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>
#include <string_view>

namespace next::keep {

/// The lines that a program said and that no window has in its session yet, each one with its number, from 1 on. They are in a file,
/// because an answer without a window can be long. Windows deletes that file when this process ends, however it ends.
class KeptLines {
public:
    explicit KeptLines(const std::filesystem::path& file);
    ~KeptLines();
    KeptLines(const KeptLines&) = delete;
    KeptLines& operator=(const KeptLines&) = delete;

    void Add(std::string_view line);
    /// One that is still here.
    std::string Read(uint64_t number) const;
    /// Lets go of the lines up to this one.
    void Forget(uint64_t number);

    /// Numbers of the first one that is here, or that will be, and of the last one that the program said.
    uint64_t First() const { return m_first; }
    uint64_t Last() const { return m_first + m_lines.size() - 1; }

private:
    struct Line {
        uint64_t from = 0;
        size_t size = 0;
        /// The line itself, when the file did not take it.
        std::string text;
    };

    /// Null when it could not be made, and then the lines stay in memory.
    void* m_file;
    uint64_t m_end = 0;
    uint64_t m_first = 1;
    std::deque<Line> m_lines;
};

} // namespace next::keep
