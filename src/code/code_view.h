#pragma once
#include "code/blocks.h"
#include "code/syntax.h"
#include "code/text_buffer.h"
#include "code/text_find.h"
#include "platform/later.h"
#include <array>
#include <imgui.h>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace next {

/// A line with something wrong in it.
struct CodeProblem {
    int line = 0;
    std::string text;
    /// Who found it: "Python", "Plugin".
    std::string source;
};

/// Git diff mark on a line in the editor gutter.
enum class LineChange { None, Added, Modified };

/// Per-line git diff marks for the code gutter.
struct CodeDiffMarks {
    std::vector<LineChange> lines;
    /// 0-based line indices after which lines were deleted (-1 = top of file).
    std::vector<int> deletedAfter;
};

/// Draws a TextBuffer and turns keys and mouse into changes of it: colors, line numbers, completion, find and minimap.
class CodeView {
public:
    CodeView(TextBuffer& buffer, const Language& language) : m_buffer(buffer), m_language(language) {}

    /// Fills the rest of the window. With a tooltip for `run`, a small button is over the text at the top right, and the
    /// answer is true when it was pressed.
    bool Draw(const std::vector<CodeProblem>& problems, const char* run, const CodeDiffMarks* diff = nullptr);
    /// Moves the cursor to a line, counted from 1, and brings it to the middle.
    void GoTo(int line);
    void OpenFind(bool replace);
    /// Where the file has tabs, null for nowhere.
    void SetTabs(std::shared_ptr<const TabbedLines> tabs) { m_tabs = std::move(tabs), m_tabStarts.clear(); }
    void Focus() { m_wantsFocus = true; }
    /// The keys go to the text, and not to Find or to another part of the window.
    bool HasKeys() const { return m_frameWithKeys >= ImGui::GetFrameCount() - 1; }
    size_t Suggestions() const { return m_suggestions.size(); }
    /// Find, or what can be closed, is not ready yet, so another frame is needed.
    bool IsSearching() const { return m_find.IsWorking() || m_areFoldsOld || m_findingFolds.IsWorking(); }
    /// Closes the smallest block around the cursor that is open, or opens the one that is closed there.
    void Fold(bool isClosed);
    void FoldAll(bool isClosed);
    int HiddenLines() const { return m_folds.HiddenLines(); }
    /// The first line on the screen, with the part of it that is above.
    float FirstLine() const;
    void ScrollTo(float line) { m_wantedLine = line; }
    /// How far the text begins under the top of its place, because the box of Find is there.
    float TextStart() const { return m_textStart; }
    /// The row where the cursor is drawn, counted from the top of the file, and how many there are.
    int CursorRow() const;
    int Rows() const { return m_folds.Rows(); }

private:
    static constexpr Position kNowhere{-1, 0};
    /// A row of the text: a line, or a part of one that is wrapped.
    struct Row {
        /// Counted from the top of the file.
        int number = 0;
        int line = 0;
        /// The letters of the line that are in it, up to the one before `end`.
        int start = 0;
        int end = 0;
        /// Columns that are empty before a part that is not the first one.
        int hang = 0;
        bool isLast = true;
    };
    struct Layout {
        /// Where the first row on the screen begins, and the text of all of them.
        ImVec2 origin;
        ImVec2 cell;
        float gutter = 0;
        int firstRow = 0;
        int firstColumn = 0;
        int lastColumn = 0;
        /// The ones on the screen, from the top. Closed blocks leave their lines out.
        std::vector<Row> rows;

        float Top(int row) const { return origin.y + static_cast<float>(row - firstRow) * cell.y; }
    };

    static float LineHeight();
    // ─── Rows ────────────────────────────────────────────────────────────
    /// The size of a letter and the room for the numbers, while the face of the code is the one in use.
    Layout Measured() const;
    /// Wraps the lines for this width when the setting is on, and keeps the first one at the top when that changes.
    void Wrap(float width);
    Row PartAt(int line, int part) const;
    Row RowAt(int number) const;
    /// The columns from the left of a row to a letter of it.
    int ColumnsTo(const Row& row, int letter) const;
    Position PlaceIn(const Row& row, int columns) const;
    /// Takes the cursor to a column of a row, this many rows further down, or to the start or the end of its row and then of its line.
    void MoveIn(const Row& row, int columns, bool extend);
    void MoveByRows(int rows, bool extend);
    void MoveToSide(bool isEnd, bool extend);
    // ─── Colors ──────────────────────────────────────────────────────────
    void Refresh();
    /// Reads the lines up to this one, for as long as a frame can wait. The next frame goes on.
    void ReadUpTo(int line);
    const std::vector<Token>& TokensOf(int line);
    // ─── Folds ───────────────────────────────────────────────────────────
    /// Looks for what can be closed: at once in a short text, and in a long one beside the window when the person rests.
    void FindFoldsOfText(bool hasChanged);
    /// The folds of the text of now, however long it is.
    void FindFoldsNow();
    /// Goes on from the same first line after some were closed or opened, with the cursor on a line that is there.
    void KeepPlace(float firstLine);
    void SetFold(int line, bool isClosed);
    /// The scroll that has a line at the top, with the part of it that is above, and the other way.
    float ScrollOf(float line) const;
    float LineOf(float scroll) const;
    /// The room that the lines that stay at the top take at this scroll, and how many they can be.
    float LeadRoom(float scroll) const;
    int MostLeads() const;
    /// The line that names a block: the one above a bracket that stands alone.
    int HeadOf(int line) const;
    // ─── Input ───────────────────────────────────────────────────────────
    void HandleInput(int page);
    void HandleKeys(int page);
    void HandleEditingKeys();
    void HandleClipboard();
    void HandleText();
    void TypeLetter(std::string_view letter);
    void HandleMouse(const Layout& layout);
    void SelectLinesAt(int line);
    /// The row under the mouse, or the nearest one.
    Row Under(const Layout& layout, ImVec2 mouse) const;
    // ─── Completion ──────────────────────────────────────────────────────
    void Suggest();
    void Accept(const std::string& word);
    bool HandleSuggestionKeys();
    void DrawSuggestions(ImVec2 below);
    // ─── Find ────────────────────────────────────────────────────────────
    void DrawFind(ImVec2 corner, float width);
    void DrawFindButtons(int perRow, bool hasCount);
    /// The keys of the options, for the text and for the box.
    void HandleFindKeys();
    /// How many matches there are, or why there are none.
    std::string FindStatus() const;
    void ToggleInSelection();
    void DrawReplace(float width);
    void CloseFind();
    /// Selects the match after the selection, the one before it, or with 0 the first one from it on.
    void Step(int direction);
    void ReplaceMatch();
    // ─── Drawing ─────────────────────────────────────────────────────────
    void Scroll(const Layout& layout, float cursorX);
    void DrawText(const Layout& layout, const std::vector<CodeProblem>& problems, const CodeDiffMarks* diff);
    void DrawSelection(const Layout& layout, Position from, Position to, ImU32 tint) const;
    void DrawSelected(const Layout& layout, const Row& row, Position from, Position to, ImU32 tint) const;
    void DrawMatches(const Layout& layout) const;
    void DrawMarks(const Layout& layout, const CodeDiffMarks& diff) const;
    void DrawGuides(const Layout& layout);
    void DrawRow(const Layout& layout, const Row& row, float top);
    static void DrawNumber(const Layout& layout, int line, float top, ImU32 tint);
    /// The first lines of the blocks at the top, over the text. Returns the room that they take.
    float DrawLeads(const Layout& layout);
    /// A dot in each space and an arrow in each tab, in what is selected or in all.
    void DrawSpaces(const Layout& layout);
    const std::vector<int>& TabsOf(int line);
    /// The arrows beside the numbers, and how many lines are hidden after each closed block.
    void DrawFolds(const Layout& layout);
    /// Where the text of a row ends on the screen.
    float EndOf(const Layout& layout, const Row& row) const;
    static std::string CountOf(const next::Fold& fold);
    static float CountWidth(const next::Fold& fold);
    void DrawProblem(const Layout& layout, const CodeProblem& problem) const;
    void DrawMinimap(ImVec2 from, ImVec2 size, const std::vector<CodeProblem>& problems);

    TextBuffer& m_buffer;
    const Language& m_language;
    /// The state before each line that was read.
    std::vector<LineState> m_states{LineState()};
    /// The colors of the lines that were on the screen since the last change.
    std::unordered_map<int, std::vector<Token>> m_tokens;
    size_t m_longest = 0;
    std::shared_ptr<const TabbedLines> m_tabs;
    /// Where the tabs of the lines that were on the screen since the last change begin.
    std::unordered_map<int, std::vector<int>> m_tabStarts;
    /// The guide of the cursor, for this line, revision and indent.
    Guide m_guide;
    std::array<int, 3> m_guideOf{-1, -1, -1};

    Folds m_folds;
    /// They are of a text of before, which changed last at this time.
    bool m_areFoldsOld = false;
    double m_changedAt = 0;
    Later<std::vector<next::Fold>> m_findingFolds;
    /// The mouse is over an arrow, a count of lines or a line that stays at the top, so a click is not for the text.
    bool m_isOverButton = false;

    std::vector<std::string> m_suggestions;
    int m_suggestion = 0;
    /// Only what the person types opens the list, not undo or a paste.
    bool m_typed = false;

    bool m_finding = false;
    bool m_replacing = false;
    bool m_focusFind = false;
    /// Selects the first match as soon as the search is done.
    bool m_wantsFirst = false;
    TextQuery m_query;
    TextFind m_find{m_buffer};
    std::string m_replace;

    bool m_wantsFocus = false;
    int m_frameWithKeys = -2;
    bool m_dragging = false;
    bool m_centersCursor = false;
    bool m_followCursor = false;
    Position m_lastCursor;
    double m_blinkStart = 0;
    float m_scrollY = 0;
    float m_scrollMax = 0;
    float m_viewHeight = 1;
    /// What the box of Find takes over the text, so that it hides no line, and what it took in the frame before.
    float m_findRoom = 0;
    float m_textStart = 0;
    float m_wantedLine = -1;
    /// The line at the top in the last frame, and the columns that lines are wrapped at, 0 for not at all.
    float m_topLine = 0;
    int m_columns = 0;
    /// The columns that the width of now has room for, since when, and whether wrapping all lines again took long.
    int m_nextColumns = 0;
    double m_resizedAt = 0;
    bool m_isWrapSlow = false;
    /// The place between two rows of a line is the start of the second one. Here the cursor is at the end of the first one.
    Position m_rowEnd = kNowhere;
    /// The column that Up and Down go back to after a shorter row, as long as the cursor is still where they left it.
    int m_wantedColumn = 0;
    Position m_wantedAt = kNowhere;
    /// Where the scroll was when the person took the slider of the minimap.
    float m_sliderStart = 0;
};

} // namespace next
