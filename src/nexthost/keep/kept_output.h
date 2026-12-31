#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace next::keep {

/// The last bytes that a program said to its terminal, as they came. Each has its number, from 1 on. They are only in memory, because
/// a terminal shows what nobody wants in a file.
class KeptOutput {
public:
    /// Bytes that are here for sure, once the program said as many.
    static constexpr size_t kMost = 1 << 20;

    /// Where a window begins that has nothing.
    struct Beginning {
        /// Number of a byte that is not in the middle of a letter or of a sequence of the terminal.
        uint64_t first = 1;
        /// The sequences that turn on and off again what the program did before it, such as the screen of a program that takes all of it.
        std::string modes;
    };

    void Add(std::string_view text);
    /// From this byte on, which has to be here still.
    std::string_view Read(uint64_t from, size_t most) const;
    Beginning Begin() const;
    /// Number of the last byte that the program said.
    uint64_t Last() const { return m_first + m_text.size() - 1; }

private:
    /// Goes over the bytes that a window does not get.
    /// @ref Williams "A parser for DEC's ANSI-compatible video terminals"
    struct Gone {
        enum class Part { Text, Escape, Sequence, Words, EndOfWords };

        void Take(unsigned char letter);
        void TakeModes(bool on);

        Part part = Part::Text;
        /// What the sequence has so far.
        std::string sequence;
        std::map<int, bool> modes;
    };

    std::string m_text;
    uint64_t m_first = 1;
    Gone m_gone;
};

} // namespace next::keep
