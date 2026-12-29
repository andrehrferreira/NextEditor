#pragma once
#include <compare>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// Spaces of one level of indentation, from the settings.
int IndentSize();

/// The same text with the tabs that `original` had. A buffer holds spaces instead, so without this a line that nobody
/// touched would change in the file. `tab` is how many spaces a tab became when the text was loaded.
std::string WithTabsOf(const std::string& text, const std::string& original, int tab);

/// The text as a buffer holds it: `tab` spaces for each tab, and lines that end with \n alone. For any thread, as it reads no settings.
std::string AsShown(std::string_view text, int tab);

/// A place between two characters. `column` counts bytes, and never falls inside a character of more than one byte.
struct Position {
    int line = 0;
    int column = 0;
    auto operator<=>(const Position&) const = default;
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

    // ─── Changes, each one a step of undo ────────────────────────────────
    /// Replaces the selection. Letters typed one after the other join into one step.
    void Type(std::string_view text);
    /// New line that keeps the indentation, one deeper after an opening word or bracket.
    void NewLine();
    /// Removes the selection or one character. `forward` is Delete, otherwise Backspace.
    void Erase(bool forward, bool wholeWord);
    void Indent(bool less);
    void ToggleComment(std::string_view mark);
    /// Copies the lines of the selection below themselves.
    void DuplicateLines();
    void MoveLines(int direction);
    void ReplaceAll(std::string_view text, std::string label);
    void Replace(Position from, Position to, std::string_view text, std::string label);

    const std::string* UndoLabel() const { return m_undo.empty() ? nullptr : &m_undo.back().label; }
    const std::string* RedoLabel() const { return m_redo.empty() ? nullptr : &m_redo.back().label; }
    void Undo() { Swap(m_undo, m_redo); }
    void Redo() { Swap(m_redo, m_undo); }
    int Revision() const { return m_revision; }
    bool IsDirty() const { return m_revision != m_savedRevision; }
    void MarkSaved() { m_savedRevision = m_revision; }
    /// The first line that changed since the last call, or a number after the last line when none did.
    int TakeFirstChanged() { return std::exchange(m_firstChanged, std::numeric_limits<int>::max()); }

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
    Position EndOfText() const { return {static_cast<int>(m_lines.size()) - 1, static_cast<int>(m_lines.back().size())}; }
    /// Changes the lines without a step of undo. Returns the end of the inserted text.
    Position Splice(Position from, Position to, std::string_view text);
    void Swap(std::vector<Change>& from, std::vector<Change>& to);
    /// Replaces whole lines, keeping the selection on them.
    void ReplaceLines(int first, int last, const std::vector<std::string>& lines, std::string label);
    Position Beside(Position position, int direction) const;

    std::vector<std::string> m_lines{""};
    std::vector<Change> m_undo;
    std::vector<Change> m_redo;
    bool m_joinTyping = false;
    int m_wantedColumn = -1;
    int m_revision = 0;
    int m_savedRevision = 0;
    int m_lastRevision = 0;
    int m_firstChanged = 0;
};

} // namespace next
