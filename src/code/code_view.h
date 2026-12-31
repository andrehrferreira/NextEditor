#pragma once
#include "code/blocks.h"
#include "code/code_help.h"
#include "code/syntax.h"
#include "code/text_buffer.h"
#include "code/text_find.h"
#include "platform/later.h"
#include <array>
#include <imgui.h>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace next {

enum class ProblemLevel { Error, Warning, Information, Hint };

/// A line with something wrong in it.
struct CodeProblem {
    int line = 0;
    std::string text;
    /// Who found it: "Python", "Plugin".
    std::string source;
    ProblemLevel level = ProblemLevel::Error;
    /// The exact letters. The whole line when both are the same.
    Position from{};
    Position to{};
    bool operator==(const CodeProblem&) const = default;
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
    bool IsSearching() const { return m_find.IsWorking() || m_areFoldsOld || m_findingFolds.IsWorking() || WaitsForHelp(); }
    // ─── Help of a language server ───────────────────────────────────────
    /// What the view wants to know, each question once. One about a text of before is left out.
    std::vector<CodeQuestion> TakeQuestions();
    /// The answers. `isWhole` when more letters need no other question. Places are of the text as it is now.
    void OfferSuggestions(int number, std::vector<Suggestion> words, bool isWhole);
    void OfferHover(int number, std::string text);
    void OfferSignature(int number, std::optional<CodeSignature> signature);
    /// Whether somebody can answer a question of this kind.
    void SetHelps(CodeQuestion::Kind kind, bool helps) { m_helps[static_cast<size_t>(kind)] = helps; }
    bool Helps(CodeQuestion::Kind kind) const { return m_helps[static_cast<size_t>(kind)]; }
    void AskAtCursor(CodeQuestion::Kind kind) { Ask(kind, m_buffer.cursor, ""); }
    /// For the tests.
    std::string HelpState() const;
    /// Closes the smallest block around the cursor that is open, or opens the one that is closed there.
    void Fold(bool isClosed);
    void FoldAll(bool isClosed);
    int HiddenLines() const { return m_folds.HiddenLines(); }
    /// The first line on the screen, with the part of it that is above.
    float FirstLine() const;
    void ScrollTo(float line) { m_wantedLine = line; }
    /// One more cursor for each one, a row higher for -1 and lower for 1.
    void AddCursors(int direction);
    /// The next place with the text of the selection, or all of them, as TextBuffer has it. Capital letters count when Find says so.
    void SelectNext() { m_buffer.SelectNext(m_query.matchesCase); }
    bool SelectAllSame() { return m_buffer.SelectAllSame(m_query.matchesCase); }
    /// How far the text begins under the top of its place, because the box of Find is there.
    float TextStart() const { return m_textStart; }
    /// The row where the cursor is drawn, counted from the top of the file, and how many there are.
    int CursorRow() const { return RowOf(m_buffer.cursor, m_buffer.isAtRowEnd); }
    int Rows() const { return m_folds.Rows(); }

private:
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
    int RowOf(Position place, bool isAtRowEnd) const;
    int RowOf(const Caret& caret) const { return RowOf(caret.cursor, caret.isAtRowEnd); }
    Row PartAt(int line, int part) const;
    Row RowAt(int number) const;
    /// The columns from the left of a row to a letter of it.
    int ColumnsTo(const Row& row, int letter) const;
    Position PlaceIn(const Row& row, int columns) const;
    /// The place this many rows further down, with the column that it goes back to.
    Caret Lower(const Caret& caret, int rows) const;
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
    void Click(const Row& row, int columns, bool isOverText);
    void Drag(const Row& row, int columns);
    /// A selection in each row from the one of m_columnFrom to this one, between the same two columns.
    void SelectColumn(const Row& row, int columns);
    /// Puts the cursors that Alt keeps beside the one that the mouse has now.
    void AddKept();
    void SelectLinesAt(int line);
    /// The row under the mouse, or the nearest one.
    Row Under(const Layout& layout, ImVec2 mouse) const;
    // ─── Completion ──────────────────────────────────────────────────────
    void Ask(CodeQuestion::Kind kind, Position at, std::string letter);
    bool TakeAwaited(CodeQuestion::Kind kind, int number);
    /// Another frame is needed: for the mouse that rests over a word, or for who takes a question.
    bool WaitsForHelp() const;
    Position WordStart() const;
    void CloseSuggestions();
    void CloseSignature();
    void FollowTyping(bool hasMoved);
    void FindKnown();
    void Suggest(const std::string& letter);
    void Join();
    std::string Replaced(const Suggestion& word) const;
    void Accept(const Suggestion& word);
    bool HandleSuggestionKeys();
    void DrawSuggestions(ImVec2 below);
    void DrawSignature(ImVec2 below);
    std::optional<TextBuffer::Part> WordUnder(const Row& row, float columns) const;
    void FollowMouse(std::optional<TextBuffer::Part> under);
    bool GoesByClick() const;
    void DrawHover(const Layout& layout) const;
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
    void Scroll(const Layout& layout);
    /// Whether to go there, for the cursor that was added last or for the first one.
    bool HasMoved() const { return m_buffer.cursor != m_lastCursor || m_buffer.Newest().cursor != m_lastNewest; }
    bool IsOnScreen(const Caret& caret) const;
    void DrawText(const Layout& layout, const std::vector<CodeProblem>& problems, const CodeDiffMarks* diff);
    void DrawSelection(const Layout& layout, Position from, Position to, ImU32 tint) const;
    void DrawSelected(const Layout& layout, const Row& row, Position from, Position to, ImU32 tint) const;
    void DrawMatches(const Layout& layout) const;
    void DrawMarks(const Layout& layout, const CodeDiffMarks& diff) const;
    void DrawBrackets(const Layout& layout, const std::vector<Caret>& carets);
    void DrawGuides(const Layout& layout);
    void DrawRow(const Layout& layout, const Row& row, float top);
    static void DrawNumber(const Layout& layout, int line, float top, ImU32 tint);
    /// The first lines of the blocks at the top, over the text. Returns the room that they take.
    float DrawLeads(const Layout& layout);
    /// A dot in each space and an arrow in each tab, in what is selected or in all.
    void DrawSpaces(const Layout& layout, const std::vector<Caret>& carets);
    void DrawSpaces(const Layout& layout, Position from, Position to);
    void DrawCursor(const Layout& layout, const Caret& caret) const;
    const std::vector<int>& TabsOf(int line);
    /// The arrows beside the numbers, and how many lines are hidden after each closed block.
    void DrawFolds(const Layout& layout);
    /// Where the text of a row ends on the screen.
    float EndOf(const Layout& layout, const Row& row) const;
    static std::string CountOf(const next::Fold& fold);
    static float CountWidth(const next::Fold& fold);
    void DrawProblem(const Layout& layout, const CodeProblem& problem, bool hasMessage) const;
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
    /// The brackets that are marked, and the revision and the cursors that they are of.
    std::vector<Position> m_brackets;
    std::pair<int, std::vector<Position>> m_bracketsOf{-1, {}};

    Folds m_folds;
    /// They are of a text of before, which changed last at this time.
    bool m_areFoldsOld = false;
    double m_changedAt = 0;
    Later<std::vector<next::Fold>> m_findingFolds;
    /// The mouse is over an arrow, a count of lines or a line that stays at the top, so a click is not for the text.
    bool m_isOverButton = false;

    std::vector<Suggestion> m_suggestions;
    int m_suggestion = 0;
    /// What a language server said for the word that begins there, and what the editor knows by itself.
    struct Served {
        std::vector<Suggestion> words;
        Position start;
        bool isWhole = false;
    };
    Served m_served;
    std::vector<Suggestion> m_known;
    /// The person went to one of the list with the arrows, so it stays the chosen one when the list changes.
    bool m_hasChosen = false;
    bool m_scrollsToChosen = false;
    int m_shownFrame = -2;
    bool m_isListAbove = false;
    /// Ctrl+Space, also where no word begins.
    bool m_wantsSuggestions = false;
    /// The last one that the person typed in this frame.
    std::string m_letter;
    int m_helpRevision = 0;
    std::optional<CodeSignature> m_signature;
    /// The last question of each kind until somebody takes it, and the number of the one whose answer is wanted, 0 for none.
    std::array<std::optional<CodeQuestion>, CodeQuestion::kKinds> m_questions;
    std::array<int, CodeQuestion::kKinds> m_awaited{};
    int m_lastQuestion = 0;
    int m_askedFrame = -2;
    /// The word under the mouse, since when, the text and the cursor of then, and what the server says about it.
    std::optional<TextBuffer::Part> m_over;
    double m_overSince = 0;
    int m_overRevision = -1;
    Position m_overCursor;
    bool m_isHoverAsked = false;
    std::string m_hover;
    std::array<bool, CodeQuestion::kKinds> m_helps{};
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
    /// The other cursors, which stay while the mouse has the one that Alt added, and where its selection began.
    std::vector<Caret> m_kept;
    Position m_dragAnchor;
    /// Where the column that the mouse selects began, null for none.
    std::optional<Position> m_columnFrom;
    /// The text that these places are in.
    int m_mouseRevision = 0;
    bool m_centersCursor = false;
    bool m_followCursor = false;
    Position m_lastCursor;
    Position m_lastNewest;
    size_t m_lastOthers = 0;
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
    /// Where the scroll was when the person took the slider of the minimap.
    float m_sliderStart = 0;
};

} // namespace next
