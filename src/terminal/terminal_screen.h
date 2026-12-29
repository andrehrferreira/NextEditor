#pragma once
#include <compare>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// One letter of a terminal. A color of 0 is the one of the theme.
struct TerminalCell {
    char32_t letter = U' ';
    uint32_t color = 0;
    uint32_t back = 0;
    bool isUnderlined = false;
    /// Not a letter of the text: the right half of the wide one before it, or with the letter 0 the end of a row where a
    /// wide one did not fit.
    bool isContinued = false;
};

struct TerminalRow {
    std::vector<TerminalCell> cells;
    /// The text goes on in the next row, because it did not fit.
    bool isWrapped = false;
};

/// A letter by the number of its row since the start, which stays the same when old rows are forgotten.
struct TerminalPlace {
    size_t row = 0;
    int column = 0;
    auto operator<=>(const TerminalPlace&) const = default;
};

/// What a program wrote to a terminal, as rows of letters. Understands the sequences of ECMA-48 and of xterm that the
/// terminal of Windows sends to who shows it.
/// @ref ECMA-48:1991 "Control Functions for Coded Character Sets"
/// @ref Dickey, Moy "XTerm Control Sequences"
class TerminalScreen {
public:
    /// `keptRows` is how many rows stay after they leave the screen.
    TerminalScreen(int columns, int rows, size_t keptRows);

    void Write(std::string_view text);
    /// Wraps the lines again: those that did not fit are joined when they do. What a program of the whole screen drew is only
    /// cut, because it draws again. The rows that the terminal of Windows drops from its screen are the ones that leave this one.
    void Resize(int columns, int rows);
    /// The same, at the place of the text where the terminal of Windows has the new size: it draws its whole screen again
    /// there, and what comes before is still for the old one.
    void ResizeAtRedraw(int columns, int rows) { m_resize = {columns, rows}; }
    bool IsResizing() const { return m_resize.has_value(); }
    /// Does not wait longer for the screen to be drawn.
    void FinishResize() { if (m_resize) Resize(m_resize->first, m_resize->second); }
    /// Places that stay at their letter when the rows change. Whoever shows the terminal puts them here and takes them back.
    std::vector<TerminalPlace> marks;

    /// What the program asked the terminal and has to receive, such as the place of the cursor. Empties it.
    std::string TakeAnswers() { return std::exchange(m_answers, {}); }

    int Columns() const { return m_columns; }
    int Rows() const { return m_rows; }
    /// Rows that left the screen and those on it, from the oldest.
    size_t Count() const { return m_past.size() + m_screen.size(); }
    const TerminalRow& Row(size_t index) const { return index < m_past.size() ? m_past[index] : m_screen[index - m_past.size()]; }
    /// Rows that were forgotten so far. Added to an index, it names a row for good.
    size_t Forgotten() const { return m_forgotten; }
    size_t CursorRow() const { return m_past.size() + static_cast<size_t>(m_row); }
    int CursorColumn() const { return m_column < m_columns ? m_column : m_columns - 1; }
    bool ShowsCursor() const { return m_showsCursor; }
    /// The program gave itself a title.
    const std::string& Title() const { return m_title; }
    /// The folder where the program says that it is, as text. Empty when it never said it.
    const std::string& Folder() const { return m_folder; }
    /// The arrows have to be sent in their second form.
    bool HasApplicationKeys() const { return m_hasApplicationKeys; }
    /// A paste has to be marked, so that the program does not run its lines.
    bool MarksPaste() const { return m_marksPaste; }
    /// A program that takes the whole screen, such as an editor of text. It has no past.
    bool IsFullScreen() const { return !m_saved.empty(); }

    /// What the program wants to know of the mouse: 1000 for its buttons, 1002 also for a drag and 1003 also for each move. 0
    /// for nothing.
    int MouseWanted() const { return m_hasLongMouse ? m_mouse : 0; }
    /// Forgets the rows that left the screen.
    void ForgetPast() { m_forgotten += m_past.size(), m_past.clear(), m_isPastBroken = false; }

    /// The letters of a row, without the spaces at the end of its line.
    std::string TextOf(size_t index) const;

private:
    enum class State { Text, Escape, Sequence, Title, TitleEscape, Ignored, IgnoredEscape, Charset };
    struct Style {
        uint32_t color = 0;
        uint32_t back = 0;
        /// 1 to 8 for the first eight colors, which bold makes bright.
        int basic = 0;
        bool isBold = false;
        bool isDim = false;
        bool isInverse = false;
        bool isUnderlined = false;
    };

    void Take(char32_t letter);
    void Control(char32_t letter);
    void Escape(char32_t letter);
    void Sequence(char letter);
    void Put(char32_t letter);
    void SetMode(bool on);
    void SetStyle();
    /// Reads "5;n" or "2;r;g;b" after 38 or 48, and moves `at` to its last number.
    uint32_t ReadColor(size_t& at) const;
    void ShowFullScreen(bool on);

    int Number(size_t at, int usual) const { return at < m_numbers.size() && m_numbers[at] > 0 ? m_numbers[at] : usual; }
    void MoveTo(int row, int column);
    void NextRow();
    /// Moves the rows between the margins. Positive goes up, and what leaves from the top of the screen is kept.
    void Scroll(int top, int count);
    void EraseRows(int from, int to);
    void EraseCells(int row, int from, int to);
    TerminalCell Blank() const;
    TerminalRow BlankRow() const { return {std::vector<TerminalCell>(static_cast<size_t>(m_columns), Blank()), false}; }
    void Keep(TerminalRow row);
    void ForgetOldest();
    /// Does what was held, because the screen is not drawn again.
    void ReleaseHeld();
    /// Does the ends of rows that were held, which are of the size of before.
    void EndHeldRows();
    /// Keeps the rows that left the screen of Windows by text that nobody had seen before it was drawn again.
    void KeepDrawnOver();
    /// By how many rows that text moved them up. All of them when none is on the screen any more.
    size_t MovedBy(std::span<const TerminalRow> before) const;
    /// Wraps the last line of the past again. Its rows had two widths, because a part of it was still on the screen.
    void JoinLastOfPast();
    std::vector<TerminalCell>& Cells(int row) { return m_screen[static_cast<size_t>(row)].cells; }

    int m_columns;
    int m_rows;
    size_t m_keptRows;
    std::deque<TerminalRow> m_past;
    std::vector<TerminalRow> m_screen;
    /// The usual screen, while a program has the whole of it.
    std::vector<TerminalRow> m_saved;
    size_t m_forgotten = 0;
    /// The last line of the past goes on in the screen, and was wrapped without that part.
    bool m_isPastBroken = false;
    /// The size that the terminal of Windows was asked for, until it draws with it.
    std::optional<std::pair<int, int>> m_resize;
    /// The rows down to the cursor when the terminal of Windows began to draw its screen again, until that is done.
    std::vector<TerminalRow> m_drawnOver;
    /// How many of them were above the cursor.
    size_t m_drawnAbove = 0;
    /// The cursor was hidden and nothing was written since, as before the whole screen is drawn again.
    bool m_mayRedraw = false;
    /// The terminal of Windows told the size of `m_resize`.
    bool m_isSizeTold = false;
    /// What came since the cursor was hidden, while the screen may be drawn again: the row where it went, and the ends of rows.
    std::optional<int> m_heldRow;
    std::string m_held;
    int m_row = 0;
    int m_column = 0;
    int m_savedRow = 0;
    int m_savedColumn = 0;
    int m_top = 0;
    int m_bottom;
    Style m_style;
    Style m_savedStyle;
    State m_state = State::Text;
    std::string m_text;
    std::string m_title;
    std::string m_folder;
    std::string m_answers;
    std::vector<int> m_numbers;
    char m_mark = 0;
    char32_t m_letter = 0;
    char32_t m_last = U' ';
    int m_missingBytes = 0;
    bool m_showsCursor = true;
    bool m_hasApplicationKeys = false;
    bool m_marksPaste = false;
    int m_mouse = 0;
    /// The form of the mouse that has no largest column, the only one that is sent.
    bool m_hasLongMouse = false;
};

} // namespace next
