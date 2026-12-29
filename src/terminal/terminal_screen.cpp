#include "terminal/terminal_screen.h"
#include <imgui_internal.h>
#include <algorithm>
#include <format>
#include <imgui.h>
#include <iterator>
#include <span>
#include <utility>

namespace next {
namespace {

constexpr int kTab = 8;
constexpr size_t kLongestTitle = 256;
/// Of what comes as a title. A folder can be long.
constexpr size_t kLongestText = 4096;
constexpr size_t kMostNumbers = 32;
constexpr int kLargestNumber = 9999;

/// The colors of a terminal in the dark theme of VS Code: black, red, green, yellow, blue, magenta, cyan and white, and
/// then the bright ones.
constexpr uint32_t kColors[] = {IM_COL32(0, 0, 0, 255),       IM_COL32(205, 49, 49, 255),   IM_COL32(13, 188, 121, 255), IM_COL32(229, 229, 16, 255),
                                IM_COL32(36, 114, 200, 255),  IM_COL32(188, 63, 188, 255),  IM_COL32(17, 168, 205, 255), IM_COL32(229, 229, 229, 255),
                                IM_COL32(102, 102, 102, 255), IM_COL32(241, 76, 76, 255),   IM_COL32(35, 209, 139, 255), IM_COL32(245, 245, 67, 255),
                                IM_COL32(59, 142, 234, 255),  IM_COL32(214, 112, 214, 255), IM_COL32(41, 184, 219, 255), IM_COL32(229, 229, 229, 255)};
/// What an inverted cell uses in the place of the colors of the theme.
constexpr uint32_t kText = IM_COL32(204, 204, 204, 255);
constexpr uint32_t kBackground = IM_COL32(24, 24, 24, 255);

/// Color of the table of 256: the 16 above, a cube of 6 by 6 by 6 and 24 grays.
/// @ref Dickey, Moy "XTerm Control Sequences", the file 256colres.h
uint32_t ColorOf(int number) {
    if (number < 0 || number > 255) return 0;
    if (number < 16) return kColors[number];
    if (number >= 232) {
        const int gray = 8 + (number - 232) * 10;
        return IM_COL32(gray, gray, gray, 255);
    }
    const auto level = [](int step) { return step ? 55 + step * 40 : 0; };
    number -= 16;
    return IM_COL32(level(number / 36), level(number / 6 % 6), level(number % 6), 255);
}

struct Range {
    char32_t first;
    char32_t last;
};
/// Letters of two cells: those of Asia and the pictures. They are the ones that the console of Windows 11 gives two cells, which
/// decides where the cursor of a program is.
/// @ref Unicode Standard Annex 11 "East Asian Width", the classes W and F
constexpr Range kWide[] = {{0x1100, 0x115F}, {0x231A, 0x231B}, {0x2329, 0x232A}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0}, {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615}, {0x2648, 0x2653},
                           {0x267F, 0x267F}, {0x2693, 0x2693}, {0x26A1, 0x26A1}, {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5}, {0x26CE, 0x26CE}, {0x26D4, 0x26D4}, {0x26EA, 0x26EA},
                           {0x26F2, 0x26F3}, {0x26F5, 0x26F5}, {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705}, {0x270A, 0x270B}, {0x2728, 0x2728}, {0x274C, 0x274C}, {0x274E, 0x274E},
                           {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797}, {0x27B0, 0x27B0}, {0x27BF, 0x27BF}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55}, {0x2E80, 0x2E99},
                           {0x2E9B, 0x2EF3}, {0x2F00, 0x2FD5}, {0x2FF0, 0x2FFB}, {0x3000, 0x303E}, {0x3041, 0x3096}, {0x3099, 0x30FF}, {0x3105, 0x312F}, {0x3131, 0x318E}, {0x3190, 0x31E3},
                           {0x31F0, 0x321E}, {0x3220, 0x3247}, {0x3250, 0xA48C}, {0xA490, 0xA4C6}, {0xA960, 0xA97C}, {0xAC00, 0xFAFF}, {0xFE10, 0xFE19}, {0xFE30, 0xFE52}, {0xFE54, 0xFE66},
                           {0xFE68, 0xFE6B}, {0xFF01, 0xFF60}, {0xFFE0, 0xFFE6}, {0x1F004, 0x1F004}, {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F1E6, 0x1F202},
                           {0x1F210, 0x1F23B}, {0x1F240, 0x1F248}, {0x1F250, 0x1F251}, {0x1F260, 0x1F265}, {0x1F300, 0x1F320}, {0x1F32D, 0x1F335}, {0x1F337, 0x1F37C}, {0x1F37E, 0x1F393},
                           {0x1F3A0, 0x1F3CA}, {0x1F3CF, 0x1F3D3}, {0x1F3E0, 0x1F3F0}, {0x1F3F4, 0x1F3F4}, {0x1F3F8, 0x1F43E}, {0x1F440, 0x1F440}, {0x1F442, 0x1F4FC}, {0x1F4FF, 0x1F53D},
                           {0x1F54B, 0x1F54E}, {0x1F550, 0x1F567}, {0x1F57A, 0x1F57A}, {0x1F595, 0x1F596}, {0x1F5A4, 0x1F5A4}, {0x1F5FB, 0x1F64F}, {0x1F680, 0x1F6C5}, {0x1F6CC, 0x1F6CC},
                           {0x1F6D0, 0x1F6D2}, {0x1F6D5, 0x1F6D7}, {0x1F6DC, 0x1F6DF}, {0x1F6EB, 0x1F6EC}, {0x1F6F4, 0x1F6FC}, {0x1F7E0, 0x1F7EB}, {0x1F7F0, 0x1F7F0}, {0x1F90C, 0x1F93A},
                           {0x1F93C, 0x1F945}, {0x1F947, 0x1F9FF}, {0x1FA70, 0x1FA7C}, {0x1FA80, 0x1FA88}, {0x1FA90, 0x1FABD}, {0x1FABF, 0x1FAC5}, {0x1FACE, 0x1FADB}, {0x1FAE0, 0x1FAE8},
                           {0x1FAF0, 0x1FAF8}, {0x20000, 0x3FFFD}};
/// Marks that sit on the letter before them.
constexpr Range kNarrow[] = {{0x0300, 0x036F}, {0x200B, 0x200F}, {0x20D0, 0x20FF}, {0xFE00, 0xFE0E}, {0xFEFF, 0xFEFF}};
/// Makes a picture of the sign before it, which then has two cells.
constexpr char32_t kPicture = 0xFE0F;

bool IsIn(std::span<const Range> ranges, char32_t letter) {
    const auto range = std::ranges::lower_bound(ranges, letter, {}, &Range::last); // they are in order
    return range != ranges.end() && letter >= range->first;
}

uint32_t Dimmed(uint32_t color) { return (color & 0x00FFFFFFu) | 0x90000000u; }

/// Cells of a row up to its last letter.
size_t LengthOf(const TerminalRow& row) {
    const auto last = std::ranges::find_if(row.cells.rbegin(), row.cells.rend(), [](const TerminalCell& cell) { return cell.letter != U' ' || cell.isContinued; });
    return static_cast<size_t>(row.cells.rend() - last);
}

/// Places by the number of their row, before and after the rows changed.
struct MovedPlaces {
    std::span<const TerminalPlace> before;
    std::span<TerminalPlace> after;
    /// Number of the first row, before and after.
    size_t from = 0;
    size_t to = 0;
};

/// Wraps rows at another width. The last of the places can be a cursor, and the blanks before it are of its line.
std::vector<TerminalRow> WrapAgain(std::vector<TerminalRow> rows, int columns, const MovedPlaces& places, bool hasCursor) {
    const auto width = static_cast<size_t>(columns);
    std::vector<TerminalRow> wrapped;
    wrapped.reserve(rows.size());
    std::vector<TerminalCell> line;
    std::vector<size_t> starts, cuts; // where in the line each row began, and begins now
    for (size_t first = 0, last = 0; first < rows.size(); first = last + 1) {
        for (last = first; last + 1 < rows.size() && rows[last].isWrapped;) ++last;
        const bool goesOn = rows[last].isWrapped;
        size_t length = LengthOf(rows[last]);
        if (hasCursor && places.before.back().row == places.from + last) length = std::max(length, static_cast<size_t>(places.before.back().column) + 1);
        const size_t top = wrapped.size();
        starts.assign(1, 0), cuts.assign(1, 0);
        if (first == last && !goesOn && length <= width) { // most lines
            if (rows[first].cells.size() > width) rows[first].cells.resize(width);
            wrapped.push_back(std::move(rows[first]));
        } else {
            line.clear();
            for (size_t row = first; row <= last; ++row) {
                const std::vector<TerminalCell>& cells = rows[row].cells;
                line.insert(line.end(), cells.begin(), cells.end() - (rows[row].isWrapped && !cells.empty() && !cells.back().letter ? 1 : 0));
                starts.push_back(line.size());
            }
            length = goesOn ? line.size() : starts[last - first] + length;
            for (size_t at = 0; true;) {
                size_t end = std::min(at + width, length);
                const bool isCut = end < length && line[end].isContinued; // in the middle of a wide letter
                if (isCut) --end;
                const bool isLast = end >= length;
                // The color after the last letter stays as far as there is room.
                const size_t shown = isLast ? std::min(at + width, line.size()) : end;
                TerminalRow& row = wrapped.emplace_back(std::vector<TerminalCell>(line.begin() + static_cast<std::ptrdiff_t>(at), line.begin() + static_cast<std::ptrdiff_t>(shown)), !isLast || goesOn);
                if (isCut) row.cells.push_back({0, 0, 0, false, true});
                if (isLast) break;
                cuts.push_back(at = end);
            }
        }
        for (size_t i = 0; i < places.before.size(); ++i) {
            const TerminalPlace& place = places.before[i];
            if (place.row < places.from + first || place.row > places.from + last) continue;
            const size_t old = place.row - places.from - first;
            const size_t offset = std::min(starts[old] + static_cast<size_t>(place.column), old + first < last ? starts[old + 1] : SIZE_MAX);
            const size_t row = static_cast<size_t>(std::ranges::upper_bound(cuts, offset) - cuts.begin()) - 1;
            places.after[i] = {places.to + top + row, static_cast<int>(std::min(offset - cuts[row], width))};
        }
    }
    return wrapped;
}

} // namespace

TerminalScreen::TerminalScreen(int columns, int rows, size_t keptRows) : m_columns(columns), m_rows(rows), m_keptRows(keptRows), m_bottom(rows - 1) { m_screen.assign(static_cast<size_t>(rows), BlankRow()); }

std::string TerminalScreen::TextOf(size_t index) const {
    std::string text;
    for (const TerminalCell& cell : Row(index).cells) {
        if (cell.isContinued) continue;
        char letter[5] = {};
        ImTextCharToUtf8(letter, cell.letter);
        text += letter;
    }
    return Row(index).isWrapped ? text : text.erase(text.find_last_not_of(' ') + 1);
}

// ─── Letters ────────────────────────────────────────────────────────────────

void TerminalScreen::Write(std::string_view text) {
    for (const char each : text) {
        const auto byte = static_cast<unsigned char>(each);
        if (m_missingBytes && (byte & 0xC0) == 0x80) {
            m_letter = m_letter << 6 | (byte & 0x3F);
            if (!--m_missingBytes) Take(m_letter);
            continue;
        }
        m_missingBytes = byte >= 0xF0 ? 3 : byte >= 0xE0 ? 2 : byte >= 0xC0 ? 1 : 0;
        if (m_missingBytes) m_letter = byte & (0x3F >> m_missingBytes);
        else Take(byte < 0x80 ? byte : 0xFFFD);
    }
}

void TerminalScreen::Take(char32_t letter) {
    constexpr char32_t kEscape = 0x1B, kBell = 7;
    switch (m_state) {
    case State::Text:
        if (letter == kEscape) m_state = State::Escape;
        else if (letter < 32) Control(letter);
        else if (letter != 127) Put(letter);
        return;
    case State::Escape: return Escape(letter);
    case State::Charset: m_state = State::Text; return;
    case State::Sequence:
        if (letter == kEscape) m_state = State::Escape;
        else if (letter < 32) Control(letter);
        else if (letter >= '0' && letter <= '9') m_numbers.back() = std::min(std::max(m_numbers.back(), 0) * 10 + static_cast<int>(letter - '0'), kLargestNumber);
        else if (letter == ';' || letter == ':') { if (m_numbers.size() < kMostNumbers) m_numbers.push_back(-1); }
        else if (letter < 0x40) m_mark = static_cast<char>(letter);
        else m_state = State::Text, Sequence(static_cast<char>(letter));
        return;
    case State::Title:
        if (letter == kBell) m_state = State::Text;
        else if (letter == kEscape) m_state = State::TitleEscape;
        else if (m_text.size() < kLongestText) {
            char bytes[5] = {};
            ImTextCharToUtf8(bytes, letter);
            m_text += bytes;
        }
        break;
    case State::TitleEscape: m_state = State::Text; break;
    case State::Ignored:
        if (letter == kEscape) m_state = State::IgnoredEscape;
        return;
    case State::IgnoredEscape: m_state = letter == '\\' ? State::Text : State::Ignored; return;
    }
    // "0;text" and "2;text" are titles, "9;9;folder" says where a shell is, and the others are not for this terminal.
    if (m_state != State::Text) return;
    if (m_text.starts_with("0;") || m_text.starts_with("2;")) m_title = m_text.substr(2, kLongestTitle);
    else if (m_text.starts_with("9;9;")) m_folder = m_text.substr(4), std::erase(m_folder, '"');
}

void TerminalScreen::Control(char32_t letter) {
    if (m_resize && m_mayRedraw && (letter == '\r' || letter == '\n')) return void(m_held += static_cast<char>(letter));
    ReleaseHeld();
    if (letter == '\r') m_column = 0;
    else if (letter == '\n' || letter == 11 || letter == 12) NextRow();
    else if (letter == '\b') m_column = std::max(0, std::min(m_column, m_columns - 1) - 1);
    else if (letter == '\t') m_column = std::min((m_column / kTab + 1) * kTab, m_columns - 1);
}

void TerminalScreen::Escape(char32_t letter) {
    m_state = State::Text;
    if (letter != '[' && letter != ']') ReleaseHeld();
    if (letter == '[') m_state = State::Sequence, m_numbers.assign(1, -1), m_mark = 0;
    else if (letter == ']') m_state = State::Title, m_text.clear();
    else if (letter == 'P' || letter == 'X' || letter == '^' || letter == '_') m_state = State::Ignored;
    else if (letter == '(' || letter == ')' || letter == '*' || letter == '+' || letter == '#') m_state = State::Charset;
    else if (letter == '7') m_savedRow = m_row, m_savedColumn = m_column, m_savedStyle = m_style;
    else if (letter == '8') MoveTo(m_savedRow, m_savedColumn), m_style = m_savedStyle;
    else if (letter == 'D') NextRow();
    else if (letter == 'E') m_column = 0, NextRow();
    else if (letter == 'M') {
        if (m_row == m_top) Scroll(m_top, -1);
        else m_row = std::max(0, m_row - 1);
    } else if (letter == 'c') {
        m_style = {}, m_top = 0, m_bottom = m_rows - 1, m_showsCursor = true, m_hasApplicationKeys = m_marksPaste = m_hasLongMouse = false, m_mouse = 0;
        EraseRows(0, m_rows), MoveTo(0, 0);
    }
}

void TerminalScreen::Put(char32_t letter) {
    if (IsIn(kNarrow, letter)) return;
    if (m_mayRedraw) ReleaseHeld();
    if (m_isSizeTold) FinishResize(); // it is not drawn again
    if (letter == kPicture) {
        if (m_column > 0 && m_column < m_columns) {
            std::vector<TerminalCell>& cells = Cells(m_row);
            const TerminalCell& sign = cells[static_cast<size_t>(m_column) - 1];
            cells[static_cast<size_t>(m_column++)] = {U' ', sign.color, sign.back, sign.isUnderlined, true};
        }
        return;
    }
    const int width = letter >= 0x1100 && IsIn(kWide, letter) ? 2 : 1;
    if (m_column + width > m_columns) {
        if (m_column < m_columns) Cells(m_row).back() = {0, 0, m_style.back, false, true};
        m_screen[static_cast<size_t>(m_row)].isWrapped = true;
        m_column = 0;
        NextRow();
    }
    uint32_t color = m_style.basic ? kColors[m_style.basic - 1 + (m_style.isBold ? 8 : 0)] : m_style.color, back = m_style.back;
    if (m_style.isInverse) std::swap(color, back), color = color ? color : kBackground, back = back ? back : kText;
    if (m_style.isDim) color = Dimmed(color ? color : kText);
    std::vector<TerminalCell>& cells = Cells(m_row);
    for (int i = 0; i < width && m_column + i < m_columns; ++i) cells[static_cast<size_t>(m_column) + static_cast<size_t>(i)] = {i ? U' ' : letter, color, back, m_style.isUnderlined, i > 0};
    m_column += width; // one past the last column until the next letter comes
    if (m_column >= m_columns) m_screen[static_cast<size_t>(m_row)].isWrapped = false; // what was in the row before may have gone on
    m_last = letter;
}

// ─── Sequences ──────────────────────────────────────────────────────────────

void TerminalScreen::Sequence(char letter) {
    const int count = Number(0, 1), column = std::min(m_column, m_columns - 1);
    if (m_mark == '?' && (letter == 'h' || letter == 'l')) return KeepDrawnOver(), ReleaseHeld(), SetMode(letter == 'h');
    // The terminal of Windows goes to the first letter and draws all of its screen. It may tell the new size before that, and go to
    // the last of the new rows to end one that is still of the old size.
    if (m_resize && letter == 't') return void(m_isSizeTold = true);
    const bool goesToRow = m_resize && m_mayRedraw && letter == 'H' && Number(1, 1) == 1;
    if (goesToRow && count > 1 && count == m_resize->second && m_held.empty()) return void(m_heldRow = count - 1);
    if (goesToRow && count == 1) {
        EndHeldRows();
        FinishResize();
        if (!IsFullScreen()) m_drawnOver.assign(m_screen.begin(), m_screen.begin() + m_row + (LengthOf(m_screen[static_cast<size_t>(m_row)]) ? 1 : 0)), m_drawnAbove = static_cast<size_t>(m_row);
    }
    ReleaseHeld();
    if (m_mark == '>' || m_mark == '=' || m_mark == '<' || m_mark == '!' || m_mark == ' ' || m_mark == '$') return;
    switch (letter) {
    case 'A': return MoveTo(m_row - count, column);
    case 'B': case 'e': return MoveTo(m_row + count, column);
    case 'C': case 'a': return MoveTo(m_row, column + count);
    case 'D': return MoveTo(m_row, column - count);
    case 'E': return MoveTo(m_row + count, 0);
    case 'F': return MoveTo(m_row - count, 0);
    case 'G': case '`': return MoveTo(m_row, count - 1);
    case 'H': case 'f': return MoveTo(count - 1, Number(1, 1) - 1);
    case 'd': return MoveTo(count - 1, column);
    case 'J': {
        const int what = Number(0, 0);
        if (what == 0) EraseCells(m_row, column, m_columns), EraseRows(m_row + 1, m_rows);
        else if (what == 1) EraseRows(0, m_row), EraseCells(m_row, 0, column + 1);
        else if (what == 2) EraseRows(0, m_rows);
        else ForgetPast();
        return;
    }
    case 'K': {
        const int what = Number(0, 0);
        return EraseCells(m_row, what == 0 ? column : 0, what == 1 ? column + 1 : m_columns);
    }
    case 'L': if (m_row >= m_top && m_row <= m_bottom) Scroll(m_row, -count); return;
    case 'M': if (m_row >= m_top && m_row <= m_bottom) Scroll(m_row, count); return;
    case 'S': return Scroll(m_top, count);
    case 'T': return Scroll(m_top, -count);
    case 'X': return EraseCells(m_row, column, column + count);
    case '@': case 'P': {
        std::vector<TerminalCell>& cells = Cells(m_row);
        const auto from = cells.begin() + column;
        const auto moved = static_cast<size_t>(std::min(count, m_columns - column));
        if (letter == '@') cells.insert(from, moved, Blank()), cells.resize(static_cast<size_t>(m_columns));
        else cells.erase(from, from + static_cast<std::ptrdiff_t>(moved)), cells.resize(static_cast<size_t>(m_columns), Blank());
        return;
    }
    case 'b': for (int i = 0; i < std::min(count, m_columns * m_rows); ++i) Put(m_last); return;
    case 'm': return SetStyle();
    case 'r':
        m_top = std::clamp(count - 1, 0, m_rows - 1), m_bottom = std::clamp(Number(1, m_rows) - 1, 0, m_rows - 1);
        if (m_top >= m_bottom) m_top = 0, m_bottom = m_rows - 1;
        return MoveTo(0, 0);
    case 's': m_savedRow = m_row, m_savedColumn = m_column; return;
    case 'u': return MoveTo(m_savedRow, m_savedColumn);
    case 'n':
        if (Number(0, 0) == 5) m_answers += "\x1b[0n";
        else if (Number(0, 0) == 6) m_answers += std::format("\x1b[{};{}R", m_row + 1, column + 1);
        return;
    case 'c': m_answers += "\x1b[?1;2c"; return; // a VT100 with the advanced video option
    default: return;
    }
}

void TerminalScreen::SetMode(bool on) {
    for (const int mode : m_numbers) {
        if (mode == 1) m_hasApplicationKeys = on;
        else if (mode == 25) m_showsCursor = on, m_mayRedraw = !on;
        else if (mode == 2004) m_marksPaste = on;
        else if (mode == 1000 || mode == 1002 || mode == 1003) m_mouse = on ? mode : 0;
        else if (mode == 1006) m_hasLongMouse = on;
        else if (mode == 47 || mode == 1047 || mode == 1049) ShowFullScreen(on);
    }
}

void TerminalScreen::ShowFullScreen(bool on) {
    if (on == IsFullScreen()) return;
    if (on) {
        m_savedRow = m_row, m_savedColumn = m_column;
        m_saved = std::exchange(m_screen, std::vector<TerminalRow>(static_cast<size_t>(m_rows), BlankRow()));
        return MoveTo(0, 0);
    }
    m_screen = std::exchange(m_saved, {});
    m_top = 0, m_bottom = m_rows - 1;
    MoveTo(m_savedRow, m_savedColumn);
}

uint32_t TerminalScreen::ReadColor(size_t& at) const {
    const int kind = Number(at + 1, 0);
    if (kind == 5) return at += 2, ColorOf(Number(at, 0));
    if (kind != 2) return 0;
    at += 4;
    return IM_COL32(Number(at - 2, 0) & 255, Number(at - 1, 0) & 255, Number(at, 0) & 255, 255);
}

void TerminalScreen::SetStyle() {
    for (size_t i = 0; i < m_numbers.size(); ++i) {
        const int code = Number(i, 0);
        if (code == 0) m_style = {};
        else if (code == 1) m_style.isBold = true;
        else if (code == 2) m_style.isDim = true;
        else if (code == 4) m_style.isUnderlined = true;
        else if (code == 7) m_style.isInverse = true;
        else if (code == 22) m_style.isBold = m_style.isDim = false;
        else if (code == 24) m_style.isUnderlined = false;
        else if (code == 27) m_style.isInverse = false;
        else if (code >= 30 && code <= 37) m_style.basic = code - 29;
        else if (code == 38) m_style.basic = 0, m_style.color = ReadColor(i);
        else if (code == 39) m_style.basic = 0, m_style.color = 0;
        else if (code >= 40 && code <= 47) m_style.back = kColors[code - 40];
        else if (code == 48) m_style.back = ReadColor(i);
        else if (code == 49) m_style.back = 0;
        else if (code >= 90 && code <= 97) m_style.basic = 0, m_style.color = kColors[code - 82];
        else if (code >= 100 && code <= 107) m_style.back = kColors[code - 92];
    }
}

// ─── Rows ───────────────────────────────────────────────────────────────────

TerminalCell TerminalScreen::Blank() const {
    TerminalCell cell;
    cell.back = m_style.back;
    return cell;
}

void TerminalScreen::MoveTo(int row, int column) { m_row = std::clamp(row, 0, m_rows - 1), m_column = std::clamp(column, 0, m_columns - 1); }

void TerminalScreen::NextRow() {
    if (m_row == m_bottom) Scroll(m_top, 1);
    else m_row = std::min(m_row + 1, m_rows - 1);
}

void TerminalScreen::Keep(TerminalRow row) {
    m_past.push_back(std::move(row));
    if (m_isPastBroken && !m_past.back().isWrapped) JoinLastOfPast();
    ForgetOldest();
}

void TerminalScreen::ForgetOldest() {
    for (; m_past.size() > m_keptRows; ++m_forgotten) m_past.pop_front();
}

void TerminalScreen::ReleaseHeld() {
    m_mayRedraw = false;
    if (const std::optional<int> row = std::exchange(m_heldRow, {})) MoveTo(*row, 0);
    for (const char each : std::exchange(m_held, {})) {
        if (each == '\r') m_column = 0;
        else NextRow();
    }
}

void TerminalScreen::EndHeldRows() {
    if (std::exchange(m_heldRow, {})) m_column = 0; // that row counts in the new size, so only its first column is of use here
    TerminalRow& row = m_screen[static_cast<size_t>(m_row)];
    // The line of a full row goes on in the next one, as far as is known. When it ended there, the drawn screen shows that.
    if (m_held.contains('\n') && LengthOf(row) == static_cast<size_t>(m_columns)) row.isWrapped = true;
    ReleaseHeld();
}

void TerminalScreen::KeepDrawnOver() {
    std::vector<TerminalRow> before = std::exchange(m_drawnOver, {});
    if (before.empty() || (m_row < m_rows - 1 && !LengthOf(m_screen.back()))) return; // there was room for all of it
    const size_t moved = MovedBy(before);
    if (moved == before.size()) before.back().isWrapped = false; // what it went on with was never seen
    for (size_t row = 0; row < moved; ++row) Keep(std::move(before[row]));
}

size_t TerminalScreen::MovedBy(std::span<const TerminalRow> before) const {
    const auto isSame = [](const TerminalRow& one, const TerminalRow& other) { return std::ranges::equal(one.cells, other.cells, {}, &TerminalCell::letter, &TerminalCell::letter); };
    const std::span<const TerminalRow> above = before.first(m_drawnAbove);
    // The first move with which all rows above the cursor are there, and that of the cursor up to `length`: it may have more text now.
    const auto findMove = [&](size_t length) {
        size_t by = 0;
        const auto fits = [&] {
            const std::span<const TerminalRow> kept = above.subspan(std::min(by, above.size()));
            return (length || std::ranges::any_of(kept, [](const TerminalRow& row) { return LengthOf(row) > 0; })) && std::ranges::equal(kept, std::span(m_screen).first(kept.size()), isSame) &&
                std::ranges::equal(std::span(before.back().cells).first(length), std::span(m_screen[kept.size()].cells).first(length), {}, &TerminalCell::letter, &TerminalCell::letter);
        };
        while (by < before.size() && !fits()) ++by;
        return by;
    };
    // Text that only follows leaves all the rows down to the cursor as they were.
    if (const size_t by = findMove(before.size() > above.size() ? LengthOf(before.back()) : 0); by < before.size()) return by;
    // Some were written again. A row that is there once says where it is now, but text never moves one down.
    std::vector<size_t> votes(before.size());
    for (size_t row = 0; row < before.size(); ++row) {
        const auto isThis = [&](const TerminalRow& other) { return isSame(before[row], other); };
        if (!LengthOf(before[row]) || std::ranges::count_if(before, isThis) != 1 || std::ranges::count_if(m_screen, isThis) != 1) continue;
        if (const auto now = static_cast<size_t>(std::ranges::find_if(m_screen, isThis) - m_screen.begin()); now <= row) ++votes[row - now];
    }
    if (const auto most = std::ranges::max_element(votes); *most) return static_cast<size_t>(most - votes.begin());
    return findMove(0);
}

void TerminalScreen::JoinLastOfPast() {
    m_isPastBroken = false;
    size_t first = m_past.size() - 1;
    while (first > 0 && m_past[first - 1].isWrapped) --first;
    const auto from = m_past.begin() + static_cast<std::ptrdiff_t>(first);
    std::vector<TerminalRow> line(std::make_move_iterator(from), std::make_move_iterator(m_past.end()));
    m_past.erase(from, m_past.end());
    const size_t name = m_forgotten + first, before = line.size();
    const std::vector<TerminalPlace> places = marks;
    line = WrapAgain(std::move(line), m_columns, {places, marks, name, name}, false);
    for (TerminalPlace& mark : marks)
        if (const size_t at = static_cast<size_t>(&mark - marks.data()); places[at].row >= name + before) mark.row = places[at].row - before + line.size();
    m_past.insert(m_past.end(), std::make_move_iterator(line.begin()), std::make_move_iterator(line.end()));
}

void TerminalScreen::Scroll(int top, int count) {
    KeepDrawnOver();
    const auto first = m_screen.begin() + top, end = m_screen.begin() + m_bottom + 1;
    const int moved = std::min(std::abs(count), m_bottom + 1 - top);
    if (count < 0) {
        std::rotate(first, end - moved, end);
        for (auto row = first; row != first + moved; ++row) *row = BlankRow();
        return;
    }
    for (auto row = first; row != first + moved; ++row) {
        if (top == 0 && !IsFullScreen()) Keep(std::move(*row));
        *row = BlankRow();
    }
    std::rotate(first, first + moved, end);
}

void TerminalScreen::EraseRows(int from, int to) {
    if (from == 0 && to > 0 && !IsFullScreen() && !m_past.empty()) m_past.back().isWrapped = false; // it went on in the first row
    for (int row = from; row < to; ++row) m_screen[static_cast<size_t>(row)] = BlankRow();
}

void TerminalScreen::EraseCells(int row, int from, int to) {
    std::vector<TerminalCell>& cells = Cells(row);
    std::fill(cells.begin() + from, cells.begin() + std::min(to, m_columns), Blank());
    if (to >= m_columns) m_screen[static_cast<size_t>(row)].isWrapped = false;
}

void TerminalScreen::Resize(int columns, int rows) {
    m_resize.reset(), m_isSizeTold = false;
    KeepDrawnOver();
    ReleaseHeld();
    if (columns == m_columns && rows == m_rows) return;
    const bool isFull = IsFullScreen();
    std::vector<TerminalRow>& screen = isFull ? m_saved : m_screen;
    int &row = isFull ? m_savedRow : m_row, &column = isFull ? m_savedColumn : m_column;
    const bool isAfterLast = column >= m_columns; // the next letter goes to a new row
    const size_t end = m_forgotten + m_past.size();
    std::vector<TerminalPlace> places = marks;
    places.push_back({end + static_cast<size_t>(row), std::min(column, m_columns - 1)});
    const std::vector<TerminalPlace> before = places;

    if (columns != m_columns) {
        std::vector<TerminalRow> past(std::make_move_iterator(m_past.begin()), std::make_move_iterator(m_past.end()));
        past = WrapAgain(std::move(past), columns, {before, places, m_forgotten, m_forgotten}, false);
        m_past.assign(std::make_move_iterator(past.begin()), std::make_move_iterator(past.end()));
        m_isPastBroken = !m_past.empty() && m_past.back().isWrapped;
    }
    const size_t start = m_forgotten + m_past.size();
    const size_t skipped = isFull ? marks.size() : 0; // the marks are on the screen of the program, whose rows are not wrapped
    for (size_t i = 0; i < skipped; ++i)
        if (before[i].row >= end) places[i].row = before[i].row - end + start;
    while (static_cast<int>(screen.size()) - 1 > row && !LengthOf(screen.back())) screen.pop_back();
    screen = WrapAgain(std::move(screen), columns, {std::span(before).subspan(skipped), std::span(places).subspan(skipped), end, start}, true);
    // As in the terminal of Windows, the last rows stay, but never without the cursor.
    const auto height = static_cast<size_t>(rows);
    screen.resize(std::min(screen.size(), places.back().row - start + height));
    const bool hasOtherWidth = columns != m_columns;
    m_columns = columns, m_rows = rows;
    marks = std::move(places); // with the cursor, while the rows above it change
    ForgetOldest();
    const auto left = screen.begin() + static_cast<std::ptrdiff_t>(screen.size() - std::min(screen.size(), height));
    for (auto each = screen.begin(); each != left; ++each) Keep(std::move(*each));
    screen.erase(screen.begin(), left);
    row = static_cast<int>(marks.back().row - m_forgotten - m_past.size()), column = marks.back().column + (isAfterLast ? 1 : 0);
    marks.pop_back();
    if (hasOtherWidth) m_isPastBroken = !m_past.empty() && m_past.back().isWrapped;

    m_top = 0, m_bottom = rows - 1;
    const auto fit = [&](std::vector<TerminalRow>& each) {
        each.resize(height);
        for (TerminalRow& line : each) line.cells.resize(static_cast<size_t>(columns));
    };
    fit(m_screen);
    if (isFull) fit(m_saved);
    m_row = std::clamp(m_row, 0, rows - 1), m_column = std::clamp(m_column, 0, columns);
}

} // namespace next
