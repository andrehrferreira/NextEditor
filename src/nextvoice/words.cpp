#include "nextvoice/words.h"
#include <algorithm>
#include <array>
#include <numeric>
#include <string_view>
#include <utility>

namespace next::voice {

namespace {

constexpr std::array<std::string_view, 9> kCalls{"ei", "e", "ai", "oi", "ok", "ola", "hey", "hi", "o"};

/// The letters of Portuguese and its neighbours, by the second byte after C3, from C3 80 on.
constexpr std::string_view kPlain = "aaaaaaaceeeeiiiidnooooo ouuuuy saaaaaaaceeeeiiiidnooooo ouuuuy y";

/// The Russian letters from D0 90 on, large and small, by how they sound. A space has no sound.
constexpr std::string_view kRussian = "abvgdejziiklmnoprstufhccxx i eua";

struct Word {
    std::string plain;
    size_t end = 0; // in the bytes of the text
};

std::vector<Word> Cut(const std::string& text) {
    std::vector<Word> words;
    bool isInside = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        char letter = 0;
        if (byte >= 'A' && byte <= 'Z') letter = static_cast<char>(byte - 'A' + 'a');
        else if ((byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9')) letter = static_cast<char>(byte);
        else if (byte == 0xC3 && i + 1 < text.size()) letter = kPlain[static_cast<unsigned char>(text[++i]) & 63];
        else if ((byte == 0xD0 || byte == 0xD1) && i + 1 < text.size()) {
            const int place = (byte - 0xD0) * 64 + (static_cast<unsigned char>(text[++i]) & 63) - 16;
            if (place >= 0 && place < 64) letter = kRussian[static_cast<size_t>(place % 32)];
            if (letter == ' ') continue;
        }
        if (!letter || letter == ' ') {
            isInside = false;
            continue;
        }
        if (!isInside) words.emplace_back();
        isInside = true;
        words.back().plain += letter;
        words.back().end = i + 1;
    }
    return words;
}

bool SoundsLike(const std::string& a, const std::string& b) {
    return SoundOf(a) == SoundOf(b);
}

/// The place after words that only call.
size_t AfterCalls(const std::vector<Word>& words) {
    size_t first = 0;
    while (first < words.size() && first < 2 && std::ranges::find(kCalls, words[first].plain) != kCalls.end()) ++first;
    return first;
}

/// The text after the name, when its words stand at `first`.
std::optional<std::string> After(const std::string& text, const std::vector<Word>& words, size_t first, const std::string& name, const auto& isSame) {
    const std::vector<Word> wanted = Cut(name);
    if (wanted.empty() || first + wanted.size() > words.size()) return std::nullopt;
    std::string plain, said;
    for (size_t i = 0; i < wanted.size(); ++i) {
        plain += wanted[i].plain;
        said += words[first + i].plain;
    }
    if (!isSame(said, plain)) return std::nullopt;
    const size_t end = text.find_first_not_of(" ,.;:!?-", words[first + wanted.size() - 1].end);
    return end == std::string::npos ? std::string() : text.substr(end);
}

} // namespace

size_t Distance(std::string_view a, std::string_view b) {
    std::vector<size_t> row(b.size() + 1);
    std::iota(row.begin(), row.end(), size_t{0});
    for (size_t i = 1; i <= a.size(); ++i) {
        size_t corner = std::exchange(row[0], i);
        for (size_t j = 1; j <= b.size(); ++j)
            corner = std::exchange(row[j], std::min({row[j] + 1, row[j - 1] + 1, corner + (a[i - 1] != b[j - 1])}));
    }
    return row.back();
}

std::string SoundOf(std::string_view word) {
    std::string sound;
    for (size_t i = 0; i < word.size(); ++i) {
        const char letter = word[i], next = i + 1 < word.size() ? word[i + 1] : 0;
        const bool isSoft = next == 'e' || next == 'i';
        char heard = letter;
        switch (letter) {
        case 'd': if (next == 'j') continue; break;
        case 'c': heard = next == 'h' ? 'x' : isSoft ? 's' : 'k'; break;
        case 's': if (next == 'h') heard = 'x'; break;
        case 'p': if (next == 'h') heard = 'f'; break;
        case 'g': if (isSoft) heard = 'j'; break;
        case 'r': if (!next || !std::string_view("aeiouyr").contains(next)) continue; break;
        case 'i': case 'y': heard = 'e'; break;
        case 'u': heard = 'o'; break;
        case 'w': heard = 'v'; break;
        case 'q': heard = 'k'; break;
        case 'z': heard = 's'; break;
        case 'h': continue;
        default: break;
        }
        if (!sound.ends_with(heard)) sound += heard;
    }
    return sound;
}

std::vector<std::string> Words(const std::string& text) {
    std::vector<std::string> words;
    for (Word& word : Cut(text)) words.push_back(std::move(word.plain));
    return words;
}

std::optional<std::string> AfterName(const std::string& text, const std::string& name) {
    const std::vector<Word> words = Cut(text);
    return After(text, words, AfterCalls(words), name, SoundsLike);
}

std::optional<std::string> AfterKnownName(const std::string& text, const std::string& name) {
    const std::vector<Word> words = Cut(text);
    return After(text, words, AfterCalls(words), name, [](const std::string& a, const std::string& b) { return SoundsLike(a, b) || Distance(a, b) <= b.size() / 3; });
}

std::optional<std::string> AfterNameInside(const std::string& text, const std::string& name) {
    const std::vector<Word> words = Cut(text);
    for (size_t first = 0; first < words.size(); ++first)
        if (auto rest = After(text, words, first, name, SoundsLike)) return rest;
    return std::nullopt;
}

} // namespace next::voice
