#include "nexthost/keep/kept_output.h"
#include <charconv>
#include <format>

namespace next::keep {
namespace {

constexpr size_t kRoom = KeptOutput::kMost / 4; // so that not every byte moves all the others
constexpr size_t kLongestSequence = 64, kMostModes = 64;
constexpr unsigned char kBell = 0x07, kCancel = 0x18, kSubstitute = 0x1A, kEscape = 0x1B;

bool IsIn(unsigned char letter, unsigned char first, unsigned char last) { return letter >= first && letter <= last; }

} // namespace

void KeptOutput::Gone::Take(unsigned char letter) {
    if (letter == kCancel || letter == kSubstitute) {
        part = Part::Text;
    } else if (letter == kEscape) {
        part = part == Part::Words ? Part::EndOfWords : Part::Escape;
    } else if (part == Part::Escape || part == Part::EndOfWords) {
        sequence.clear();
        if (letter == '[') part = Part::Sequence;
        else if (letter == ']' || letter == 'P' || letter == 'X' || letter == '^' || letter == '_') part = Part::Words;
        else part = IsIn(letter, 0x30, 0x7E) ? Part::Text : Part::Escape;
    } else if (part == Part::Sequence) {
        if (!IsIn(letter, 0x40, 0x7E)) {
            if (sequence.size() < kLongestSequence) sequence += static_cast<char>(letter);
            return;
        }
        if (letter == 'h' || letter == 'l') TakeModes(letter == 'h');
        part = Part::Text;
    } else if (part == Part::Words && letter == kBell) {
        part = Part::Text;
    }
}

void KeptOutput::Gone::TakeModes(bool on) {
    if (!sequence.starts_with('?')) return;
    const char* const end = sequence.data() + sequence.size();
    for (const char* at = sequence.data(); at < end;) {
        int mode = 0;
        const auto [next, problem] = std::from_chars(at + 1, end, mode); // after the ? or the ;
        if (problem != std::errc()) return;
        if (modes.contains(mode) || modes.size() < kMostModes) modes[mode] = on;
        at = next;
    }
}

void KeptOutput::Add(std::string_view text) {
    m_text.append(text);
    if (m_text.size() <= kMost + kRoom) return;
    const size_t gone = m_text.size() - kMost;
    for (size_t i = 0; i < gone; ++i) m_gone.Take(static_cast<unsigned char>(m_text[i]));
    m_text.erase(0, gone);
    m_first += gone;
}

std::string_view KeptOutput::Read(uint64_t from, size_t most) const { return std::string_view(m_text).substr(from - m_first, most); }

KeptOutput::Beginning KeptOutput::Begin() const {
    if (m_first == 1) return {}; // nothing is gone, so it begins as the program did
    Gone gone = m_gone;
    size_t at = 0;
    for (; at < m_text.size(); ++at) {
        const auto letter = static_cast<unsigned char>(m_text[at]);
        if (gone.part == Gone::Part::Text && !IsIn(letter, 0x80, 0xBF)) break; // those go on with a letter of UTF-8
        gone.Take(letter);
    }
    Beginning beginning{m_first + at, {}};
    for (const auto& [mode, on] : gone.modes) beginning.modes += std::format("\x1b[?{}{}", mode, on ? 'h' : 'l');
    return beginning;
}

} // namespace next::keep
