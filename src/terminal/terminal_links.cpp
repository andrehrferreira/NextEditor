#include "terminal/terminal_links.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <cwctype>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Rows of one line that are read before and after the one of the mouse.
constexpr int kMostRows = 20;

/// Letters with the place of each one.
struct Line {
    std::u32string text;
    std::vector<TerminalPlace> places;

    void Add(const TerminalScreen& screen, size_t index) {
        const std::vector<TerminalCell>& cells = screen.Row(index).cells;
        for (size_t column = 0; column < cells.size(); ++column)
            if (!cells[column].isContinued) text += cells[column].letter, places.push_back({screen.Forgotten() + index, static_cast<int>(column)});
    }
    TerminalRange Range(size_t from, size_t to) const { return {places[from], {places[to - 1].row, places[to - 1].column + 1}}; }
};

std::string Utf8(std::u32string_view text) {
    std::string bytes;
    for (const char32_t letter : text) {
        char each[5] = {};
        ImTextCharToUtf8(each, letter);
        bytes += each;
    }
    return bytes;
}

char32_t Small(char32_t letter) { return letter < 0x10000 ? static_cast<char32_t>(std::towlower(static_cast<wint_t>(letter))) : letter; }
bool IsDigit(char32_t letter) { return letter >= U'0' && letter <= U'9'; }
bool IsLetter(char32_t letter) { return Small(letter) >= U'a' && Small(letter) <= U'z'; }
bool IsOfLink(char32_t letter) { return letter > 32 && !std::u32string_view(U"\"'`<>|").contains(letter); }

/// Reads a number and goes to the letter after it.
int ReadNumber(std::u32string_view text, size_t& at) {
    int number = 0;
    for (; at < text.size() && IsDigit(text[at]); ++at) number = std::min(number * 10 + static_cast<int>(text[at] - U'0'), 100'000'000);
    return number;
}

/// The file of a path as programs write it, also those of Git Bash and of WSL on Windows. Empty when there is none.
fs::path FileOf(std::string path, const fs::path& folder) {
    if (*kProgramEnding && path.starts_with("/mnt/")) path.erase(0, 4);
    if (*kProgramEnding && path.size() > 2 && path[0] == '/' && IsLetter(static_cast<unsigned char>(path[1])) && path[2] == '/') path = std::string{path[1], ':'} + path.substr(2); // "/c/work" is "c:/work"
    if (path.empty() || path.starts_with("//") || path.starts_with("\\\\")) return {};
    const auto exists = [](const fs::path& file) {
        std::error_code problem;
        return fs::is_regular_file(file, problem);
    };
    if (const fs::path file = folder / PathFrom(path); exists(file)) return file;
    if (const fs::path file = path.starts_with("a/") || path.starts_with("b/") ? folder / PathFrom(path.substr(2)) : fs::path(); !file.empty() && exists(file)) return file; // of git diff
    return {};
}

std::optional<TerminalLink> FileIn(const Line& line, size_t from, size_t to, const fs::path& folder) {
    const std::u32string_view text(line.text);
    while (from < to && std::u32string_view(U"([{").contains(text[from])) ++from;
    size_t end = to;
    int number = 0;
    // The number is after the path, and what follows it is not of the link: "a.cpp:12:int main()".
    for (size_t at = from + 2; at + 1 < to; ++at) {
        if ((text[at] != U':' && text[at] != U'(') || !IsDigit(text[at + 1])) continue;
        end = at++;
        number = ReadNumber(text, at);
        if (at + 1 < to && (text[at] == U':' || text[at] == U',') && IsDigit(text[at + 1])) ++at, ReadNumber(text, at);
        to = at;
        break;
    }
    while (!number && end > from && std::u32string_view(U".,;:)]}").contains(text[end - 1])) to = --end;
    constexpr std::u32string_view kPython = U"\", line ";
    if (text.substr(end).starts_with(kPython)) {
        size_t at = end + kPython.size();
        number = ReadNumber(text, at);
    }
    const fs::path file = end > from ? FileOf(Utf8(text.substr(from, end - from)), folder) : fs::path();
    if (file.empty()) return {};
    return TerminalLink{line.Range(from, to), PathText(file) + (number ? std::format(":{}", number) : "")};
}

} // namespace

std::optional<TerminalLink> LinkAt(const TerminalScreen& screen, TerminalPlace at, const fs::path& folder) {
    if (at.row < screen.Forgotten() || at.row - screen.Forgotten() >= screen.Count()) return {};
    size_t first = at.row - screen.Forgotten(), last = first;
    for (int i = 0; i < kMostRows && first > 0 && screen.Row(first - 1).isWrapped; ++i) --first;
    for (int i = 0; i < kMostRows && last + 1 < screen.Count() && screen.Row(last).isWrapped; ++i) ++last;
    Line line;
    for (size_t row = first; row <= last; ++row) line.Add(screen, row);
    const size_t mouse = static_cast<size_t>(std::ranges::find(line.places, at) - line.places.begin());
    if (mouse >= line.text.size() || !IsOfLink(line.text[mouse])) return {};

    size_t from = mouse, to = mouse + 1;
    while (from > 0 && IsOfLink(line.text[from - 1])) --from;
    while (to < line.text.size() && IsOfLink(line.text[to])) ++to;
    const std::u32string_view word = std::u32string_view(line.text).substr(from, to - from);
    if (const size_t web = std::min(word.find(U"https://"), word.find(U"http://")); web != std::u32string_view::npos) {
        from += web;
        const bool hasOpened = word.substr(web).contains(U'(');
        while (to > from && std::u32string_view(hasOpened ? U".,;:!?]}" : U".,;:!?)]}").contains(line.text[to - 1])) --to;
        if (mouse < from || mouse >= to) return {};
        return TerminalLink{line.Range(from, to), Utf8(std::u32string_view(line.text).substr(from, to - from))};
    }
    // Between quotes a path can have spaces.
    const size_t opens = line.text.rfind(U'"', mouse), closes = line.text.find(U'"', mouse);
    if (opens != std::u32string::npos && closes != std::u32string::npos)
        if (const std::optional<TerminalLink> link = FileIn(line, opens + 1, closes, folder)) return link;
    return FileIn(line, from, to, folder);
}

std::vector<TerminalRange> FindText(const TerminalScreen& screen, std::string_view text) {
    std::u32string wanted;
    for (const char *at = text.data(), *end = at + text.size(); at < end;) {
        unsigned int letter = 0;
        at += ImTextCharFromUtf8(&letter, at, end);
        wanted += Small(letter);
    }
    std::vector<TerminalRange> found;
    if (wanted.empty()) return found;
    Line line;
    for (size_t row = 0; row < screen.Count(); ++row) {
        line.Add(screen, row);
        if (screen.Row(row).isWrapped && row + 1 < screen.Count()) continue; // the line goes on
        std::ranges::transform(line.text, line.text.begin(), Small);
        for (size_t at = line.text.find(wanted); at != std::u32string::npos; at = line.text.find(wanted, at + wanted.size())) found.push_back(line.Range(at, at + wanted.size()));
        line.text.clear(), line.places.clear();
    }
    return found;
}

} // namespace next
