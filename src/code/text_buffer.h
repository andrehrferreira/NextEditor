#pragma once
#include <compare>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace next {

/// Spaces of one level of indentation, from the settings.
int IndentSize();

/// Where a file has tabs. A buffer holds spaces instead, `tab` of them for each one.
class TabbedLines {
public:
    TabbedLines(std::string_view original, int tab);
    /// A line of the buffer as it goes to the file. One that nobody touched is as it was, and a new one begins with tabs when others do.
    std::string InFile(const std::string& line) const;
    /// The column where each tab of a line of the buffer begins.
    std::vector<int> StartsIn(const std::string& line) const;
    int Size() const { return m_tab; }

private:
    int m_tab;
    bool m_indentsWithTabs = false;
    std::unordered_map<std::string, std::string> m_known;
};

/// The same text with the tabs that `original` had, so that a line that nobody touched does not change in the file.
std::string WithTabsOf(const std::string& text, const std::string& original, int tab);

/// The text as a buffer holds it: `tab` spaces for each tab, and lines that end with \n alone. For any thread, as it reads no settings.
std::string AsShown(std::string_view text, int tab);

/// A place between two characters. `column` counts bytes, and never falls inside a character of more than one byte.
struct Position {
    int line = 0;
    int column = 0;
    auto operator<=>(const Position&) const = default;
};

/// The lines that a change touched: from `first` on, up to the last `after` lines of the text, which are as before.
struct ChangedLines {
    int first = std::numeric_limits<int>::max();
    int after = std::numeric_limits<int>::max();
};

enum class Movement { Left, Right, Up, Down, WordLeft, WordRight, LineStart, LineEnd, PageUp, PageDown, Start, End };

/// The text of a file being edited, with its cursor and its undo. Knows nothing about drawing.
class TextBuffer {
public:
    explicit TextBuffer(std::string_view text) { Load(text); }

    const std::vector<std::string>& Lines() const { return m_lines; }
    std::string Text() const { return TextBetween({0, 0}, EndOfText()); }
    std::string TextBetween(Position from, Position to) const;
    std::string SelectedText() const { return TextBetween(SelectionStart(), SelectionEnd()); }
    /// The part of a word that ends at the cursor.
    std::string WordBeforeCursor() const;

    // ─── Cursor ──────────────────────────────────────────────────────────
    /// The cursor, and where the selection started. Equal when nothing is selected.
    Position cursor;
    Position anchor;
    bool HasSelection() const { return cursor != anchor; }
    Position SelectionStart() const { return std::min(cursor, anchor); }
    Position SelectionEnd() const { return std::max(cursor, anchor); }
    void MoveTo(Position position, bool extend);
    void Move(Movement movement, bool extend, int page = 1);
    void SelectAll();
    void SelectWordAt(Position position);
    void SelectLineAt(int line);
    Position Clamp(Position position) const;
    /// The bracket that pairs with the one at the cursor, or the cursor when there is none.
    Position MatchingBracket() const;

    struct Part {
        Position from, to;
    };
    /// A part of the text that somebody works in, such as the one that Find looks at. It follows the changes of the text.
    std::optional<Part> part;

    // ─── Changes, each one a step of undo ────────────────────────────────
    /// Replaces the selection. Letters typed one after the other join into one step.
    void Type(std::string_view text);
    /// Types a sign that begins something, with what closes it after the cursor.
    void TypePair(char open, std::string_view closing);
    /// Goes over the closing sign at the cursor if TypePair put it in. Returns whether it did.
    bool TypeOver(char closing);
    /// Puts the signs around the selection, which stays.
    void Surround(char open, char closing);
    /// New line that keeps the indentation, one deeper after an opening word or bracket. What closes the bracket goes to a line of its own.
    void NewLine();
    /// Removes the selection or one character, and with it what TypePair put after it. `forward` is Delete, otherwise Backspace.
    void Erase(bool forward, bool wholeWord);
    void Indent(bool less);
    void ToggleComment(std::string_view mark);
    // The lines of the selection, or the one of the cursor.
    /// The cursor goes with the copy that is above for -1 and below for 1.
    void CopyLines(int direction);
    void MoveLines(int direction);
    /// Makes one line of them, with one space between two. A line alone takes the one below it.
    void JoinLines();
    /// By the alphabet of the person, large and small letters together. Without a selection it sorts the whole text.
    void SortLines(bool descending);
    void ReplaceAll(std::string_view text, std::string label);
    void Replace(Position from, Position to, std::string_view text, std::string label);

    const std::string* UndoLabel() const { return m_undo.empty() ? nullptr : &m_undo.back().label; }
    const std::string* RedoLabel() const { return m_redo.empty() ? nullptr : &m_redo.back().label; }
    void Undo() { Swap(m_undo, m_redo); }
    void Redo() { Swap(m_redo, m_undo); }
    int Revision() const { return m_revision; }
    bool IsDirty() const { return m_revision != m_savedRevision; }
    void MarkSaved() { m_savedRevision = m_revision; }
    /// What changed since the last call. `first` is after the last line when nothing did.
    ChangedLines TakeChanged() { return std::exchange(m_changed, {}); }

private:
    struct Change {
        std::string label;
        Position from;
        std::string removed;
        std::string inserted;
        Position cursorBefore, anchorBefore;
        int revisionBefore = 0;
    };
    void Load(std::string_view text);
    /// The first and the last line of the selection. One where it ends before the first letter does not count.
    std::pair<int, int> ChosenLines() const;
    Position EndOf(int line) const { return {line, static_cast<int>(m_lines[static_cast<size_t>(line)].size())}; }
    /// The place this many lines further down, or the end of the text.
    Position Lower(Position place, int lines) const;
    Position EndOfText() const { return {static_cast<int>(m_lines.size()) - 1, static_cast<int>(m_lines.back().size())}; }
    /// Changes the lines without a step of undo. Returns the end of the inserted text.
    Position Splice(Position from, Position to, std::string_view text);
    void Swap(std::vector<Change>& from, std::vector<Change>& to);
    /// Replaces whole lines, keeping the selection on them.
    void ReplaceLines(int first, int last, const std::vector<std::string>& lines, std::string label);
    Position Beside(Position position, int direction) const;

    std::vector<std::string> m_lines{""};
    /// The two signs of what TypePair put in, until the cursor leaves them. They follow the changes of the text.
    std::vector<Part> m_pairs;
    std::vector<Change> m_undo;
    std::vector<Change> m_redo;
    bool m_joinTyping = false;
    int m_wantedColumn = -1;
    int m_revision = 0;
    int m_savedRevision = 0;
    int m_lastRevision = 0;
    ChangedLines m_changed{0, 0};
};

} // namespace next
