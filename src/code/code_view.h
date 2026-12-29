#pragma once
#include "code/syntax.h"
#include "code/text_buffer.h"
#include <imgui.h>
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
    void Focus() { m_wantsFocus = true; }
    size_t Suggestions() const { return m_suggestions.size(); }
    /// The first line on the screen, with the part of it that is above.
    float FirstLine() const;
    void ScrollTo(float line) { m_wantedLine = line; }

private:
    struct Layout {
        /// Where the first line on the screen begins, and the text of all of them.
        ImVec2 origin;
        ImVec2 cell;
        float gutter = 0;
        int firstLine = 0;
        int lastLine = 0;
        int firstColumn = 0;
        int lastColumn = 0;

        float Top(int line) const { return origin.y + static_cast<float>(line - firstLine) * cell.y; }
    };

    static float LineHeight();
    // ─── Colors ──────────────────────────────────────────────────────────
    void Refresh();
    /// Reads the lines up to this one, for as long as a frame can wait. The next frame goes on.
    void ReadUpTo(int line);
    const std::vector<Token>& TokensOf(int line);
    // ─── Input ───────────────────────────────────────────────────────────
    void HandleInput(int page);
    void HandleKeys(int page);
    void HandleEditingKeys();
    void HandleClipboard();
    void HandleText();
    void HandleMouse(const Layout& layout);
    Position At(const Layout& layout, ImVec2 mouse) const;
    // ─── Completion ──────────────────────────────────────────────────────
    void Suggest();
    void Accept(const std::string& word);
    bool HandleSuggestionKeys();
    void DrawSuggestions(ImVec2 below);
    // ─── Find ────────────────────────────────────────────────────────────
    void DrawFind(ImVec2 corner, float width);
    void DrawReplace(float width);
    void CloseFind();
    /// Selects the match after the selection, the one before it, or with 0 the first one from it on.
    void Step(int direction);
    /// Number of the selected match, from 1, and 0 when none is.
    size_t CurrentMatch() const;
    void ReplaceMatch();
    void ReplaceAllMatches();
    // ─── Drawing ─────────────────────────────────────────────────────────
    void Scroll(const Layout& layout, float cursorX);
    int ColumnOf(Position place) const;
    void DrawText(const Layout& layout, const std::vector<CodeProblem>& problems, const CodeDiffMarks* diff);
    void DrawSelection(const Layout& layout, Position from, Position to, ImU32 tint) const;
    void DrawLine(const Layout& layout, int line);
    void DrawProblem(const Layout& layout, const CodeProblem& problem) const;
    void DrawMinimap(ImVec2 from, ImVec2 size, const std::vector<CodeProblem>& problems);

    TextBuffer& m_buffer;
    const Language& m_language;
    /// The state before each line that was read.
    std::vector<LineState> m_states{LineState()};
    /// The colors of the lines that were on the screen since the last change.
    std::unordered_map<int, std::vector<Token>> m_tokens;
    size_t m_longest = 0;

    std::vector<std::string> m_suggestions;
    int m_suggestion = 0;
    /// Only what the person types opens the list, not undo or a paste.
    bool m_typed = false;

    bool m_finding = false;
    bool m_replacing = false;
    bool m_focusFind = false;
    bool m_findChanged = false;
    std::string m_find;
    std::string m_replace;
    std::vector<Position> m_matches;

    bool m_wantsFocus = false;
    bool m_dragging = false;
    int m_centerLine = -1;
    bool m_followCursor = false;
    Position m_lastCursor;
    double m_blinkStart = 0;
    float m_scrollY = 0;
    float m_scrollMax = 0;
    float m_viewHeight = 1;
    float m_wantedLine = -1;
    /// Where the scroll was when the person took the slider of the minimap.
    float m_sliderStart = 0;
};

} // namespace next
