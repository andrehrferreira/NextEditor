#include "platform/programs.h"
#include "platform/windows_log.h"
#include <charconv>
#include <ranges>

namespace next {

std::string OneLine(std::string text) {
    for (const std::string_view mark : {"\u200e", "\u200f"})
        for (std::size_t at = 0; (at = text.find(mark, at)) != std::string::npos;) text.erase(at, mark.size());
    std::string line;
    for (const char letter : text) {
        const bool isSpace = letter == '\n' || letter == '\r' || letter == '\t' || letter == ' ';
        if (!isSpace) line += letter;
        else if (!line.empty() && line.back() != ' ') line += ' ';
    }
    return line;
}

std::vector<WindowsEvent> ParseWindowsLog(std::string_view text, const std::string& from) {
    std::vector<WindowsEvent> events;
    for (const auto part : std::views::split(text, '\n')) {
        const std::string_view line(part);
        const std::size_t source = line.find('\t'), id = line.find('\t', source + 1), words = line.find('\t', id + 1);
        if (source == std::string_view::npos || id == std::string_view::npos || words == std::string_view::npos) continue;
        WindowsEvent event{std::string(line.substr(0, source)), std::string(line.substr(source + 1, id - source - 1)), 0, OneLine(std::string(line.substr(words + 1)))};
        std::from_chars(line.data() + id + 1, line.data() + words, event.id);
        if (event.time >= from) events.push_back(std::move(event));
    }
    return events;
}

} // namespace next
