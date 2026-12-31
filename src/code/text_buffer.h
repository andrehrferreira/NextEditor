#pragma once
#include <algorithm>
#include <compare>
#include <functional>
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

/// One of the places where the person types, with the selection that ends there.
struct Caret {
    Position cursor;
    Position anchor;
    /// The column that Up and Down go back to after a shorter line, -1 for the one of the cursor. In the unit of who moves it.
    int wantedColumn = -1;
    /// The place between two rows of a wrapped line is the start of the second one. Here the cursor is at the end of the first one.
    bool isAtRowEnd = false;

    bool HasSelection() const { return cursor != anchor; }
    Position Start() const { return std::min(cursor, anchor); }
    Position End() const { return std::max(cursor, anchor); }
    bool operator==(const Caret&) const = default;
};

/// Text to put in the place of what is between two places.
struct TextChange {
    Position from, to;
    std::string text;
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
    /// The cursor, and where the selection started. Equal when nothing is selected. With several cursors this is the first one, or
    /// the one that ForEach is at.
    Position cursor;
    Position anchor;
    int wantedColumn = -1;
    bool isAtRowEnd = false;
    bool HasSelection() const { return cursor != anchor; }
    Position SelectionStart() const { return std::min(cursor, anchor); }
    Position SelectionEnd() const { return std::max(cursor, anchor); }
    /// Leaves one cursor, as SelectAll, SelectWordAt, SelectLineAt and Replace do.
    void MoveTo(Position position, bool extend);
    void Move(Movement movement, bool extend, int page = 1);
    void SelectAll();
    void SelectWordAt(Position position);
    void SelectLineAt(int line);
    Position Clamp(Position position) const;

    // ─── More cursors. Move and the changes go for all of them ───────────
    /// The ones beside the first, the newest at the end. No two of them touch, except for two selections side by side.
    const std::vector<Caret>& Others() const { return m_others; }
    /// All of them, the first one at the front.
    std::vector<Caret> Carets() const;
    /// The one that was added last.
    Caret Newest() const { return m_others.empty() ? First() : m_others.back(); }
    /// The first one of these stays when the others go. Needs at least one.
    void SetCarets(const std::vector<Caret>& carets);
    void KeepFirst() { m_others.clear(); }
    /// Does it once for each cursor, which is in `cursor` and `anchor` then, from the top down. It can move the cursor and change the
    /// text once. All the changes together are one step of undo.
    void ForEach(const std::function<void()>& act) { ForEach(act, false); }
    /// One more cursor, or one less when there is one already.
    void ToggleCaret(Position position);
    /// Selects the word of each cursor without a selection, or the next place that has the same text as the newest selection. After a
    /// word only whole words with the same capital letters count. After a selection those letters count with `matchesCase` alone.
    void SelectNext(bool matchesCase);
    /// Selects all the places with that text. False when there are more than kMostCarets.
    bool SelectAllSame(bool matchesCase);
    static constexpr size_t kMostCarets = 10000;
    /// What a copy takes: the selections, one in each line, or the lines of the cursors when nothing is selected.
    std::string CopiedText() const;

    struct Part {
        Position from, to;
    };
    /// A part of the text that somebody works in, such as the one that Find looks at. It follows the changes of the text.
    std::optional<Part> part;
    /// The bracket at a place and the one that pairs with it, nothing when none does in as many letters as `most`.
    std::optional<Part> BracketsAt(Position place, int most = std::numeric_limits<int>::max()) const;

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
    /// Removes what CopiedText gives.
    void Cut();
    /// Each cursor gets a line of the text when there are as many of both, and all of it otherwise.
    void Paste(std::string_view text);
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

    /// All of them in one step of undo, with places of the text as it is before the first one. The cursors stay where they are in the
    /// text. False, and nothing is changed, when there are none or two of them overlap.
    bool ReplaceMany(std::vector<TextChange> changes, const std::string& label);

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
    struct Edit {
        Position from;
        std::string removed;
        std::string inserted;
    };
    /// A step of undo, with its changes in the order in which they were made.
    struct Step {
        std::string label;
        std::vector<Edit> edits;
        std::vector<Caret> before;
        /// Only with several cursors. With one it is after the text that was put in.
        std::vector<Caret> after;
        int revisionBefore = 0;
    };
    /// What was put in the place of what, as the last change did it.
    struct Spliced {
        Position from, to, end;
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
    void Swap(std::vector<Step>& from, std::vector<Step>& to);
    Caret First() const { return {cursor, anchor, wantedColumn, isAtRowEnd}; }
    void SetFirst(const Caret& caret);
    /// With `joins` the changes go into the last step of undo.
    void ForEach(const std::function<void()>& act, bool joins);
    /// The same for commands of whole lines. Cursors with a line in common are one, and with `joinsNeighbours` the ones of lines that follow too.
    void ForLines(const std::function<void()>& act, bool joinsNeighbours);
    void BeginEach(bool joins);
    void EndEach(const std::vector<Caret>& carets);
    bool HasAnySelection() const;
    /// What is asked goes for all the cursors, and not only for the one that ForEach is at.
    bool IsForAll() const { return !m_isInEach && !m_others.empty(); }
    /// Forgets the pairs that no cursor is in.
    void LeavePairs();
    /// The next place from `from` on that has this text, without going around the end. A text of several lines too.
    std::optional<Caret> FindSame(const std::vector<std::string>& pieces, Position from, bool matchesCase) const;
    /// Replaces whole lines, keeping the selection on them.
    void ReplaceLines(int first, int last, const std::vector<std::string>& lines, std::string label);
    Position Beside(Position position, int direction) const;

    std::vector<std::string> m_lines{""};
    /// The two signs of what TypePair put in, until the cursor leaves them. They follow the changes of the text.
    std::vector<Part> m_pairs;
    std::vector<Step> m_undo;
    std::vector<Step> m_redo;
    bool m_joinTyping = false;
    std::vector<Caret> m_others;
    /// ForEach is at one of the cursors, and the next change goes into the step of undo that is there.
    bool m_isInEach = false;
    bool m_goesOn = false;
    std::vector<Caret> m_before;
    std::optional<Spliced> m_spliced;
    /// SelectNext began with a word.
    bool m_onlyWords = false;
    int m_revision = 0;
    int m_savedRevision = 0;
    int m_lastRevision = 0;
    ChangedLines m_changed{0, 0};
};

} // namespace next
