#include "code/code_view.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <set>

namespace next {
namespace {

constexpr float kMinimapWidth = 84;
constexpr float kMinimapLine = 3;
constexpr float kMinimapLetter = 0.9f;
constexpr float kFindWidth = 420;
constexpr size_t kMaxSuggestions = 8;
/// Lines above and below the cursor whose words are suggested.
constexpr int kWordsAround = 10000;
constexpr size_t kMostTokens = 4000;
/// What a frame gives to read lines that are not read yet.
constexpr std::chrono::milliseconds kReadTime{4};

// Colors of the theme "Dark 2026" of VS Code.
constexpr ImU32 kCurrentLine = IM_COL32(36, 37, 38, 255);
constexpr ImU32 kSelected = IM_COL32(39, 103, 130, 221);
constexpr ImU32 kMatch = IM_COL32(39, 103, 130, 128);
constexpr ImU32 kBracket = IM_COL32(57, 148, 188, 85);
constexpr ImU32 kLineNumber = IM_COL32(133, 136, 137, 255);
constexpr ImU32 kCurrentNumber = IM_COL32(187, 190, 191, 255);
constexpr ImU32 kGuide = IM_COL32(131, 132, 133, 77);
constexpr ImU32 kWidget = IM_COL32(32, 33, 34, 255);

size_t Index(int value) { return static_cast<size_t>(value); }

bool IsWordLetter(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_'; }
bool IsContinuation(char letter) { return (static_cast<unsigned char>(letter) & 0xC0) == 0x80; }
bool IsSameLetter(char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }

/// The columns of the letter that begins at `at`: two for an emoji, none for what only joins or changes others. Only while the
/// face of the code is the one in use.
int ColumnsOf(std::string_view text, size_t at) {
    constexpr unsigned char kThreeBytes = 0xE0; // no letter with fewer is wide
    if (static_cast<unsigned char>(text[at]) < kThreeBytes) return 1;
    unsigned int letter = 0;
    ImTextCharFromUtf8(&letter, text.data() + at, text.data() + text.size());
    ImFontBaked* face = ImGui::GetFontBaked();
    return static_cast<int>(std::lround(face->GetCharAdvance(static_cast<ImWchar>(letter)) / face->GetCharAdvance('0')));
}

/// Moves `at` over a number of columns, and not past the end nor into the parts of one letter. Returns how many there were.
int Skip(std::string_view text, size_t& at, size_t end, int columns) {
    int skipped = 0;
    while (at < end) {
        const int next = ColumnsOf(text, at);
        if (skipped >= columns && next > 0) break;
        skipped += next;
        do ++at;
        while (at < end && IsContinuation(text[at]));
    }
    return skipped;
}

} // namespace

void CodeView::GoTo(int line) {
    m_buffer.MoveTo({line - 1, 0}, false);
    m_centerLine = m_buffer.cursor.line;
    m_wantsFocus = true;
}

float CodeView::FirstLine() const { return m_wantedLine >= 0 ? m_wantedLine : m_scrollY / LineHeight(); }

// ─── Colors ─────────────────────────────────────────────────────────────────

/// What is known about the text, made again only from the line that changed.
void CodeView::Refresh() {
    const std::vector<std::string>& lines = m_buffer.Lines();
    if (const size_t first = Index(m_buffer.TakeFirstChanged()); first < lines.size()) {
        m_states.resize(std::min(m_states.size(), first + 1));
        m_tokens.clear();
        m_longest = std::ranges::max(lines, {}, &std::string::size).size();
        m_findChanged = true;
    }
    if (m_tokens.size() > kMostTokens) m_tokens.clear();
    if (!std::exchange(m_findChanged, false)) return;
    m_matches.clear();
    if (!m_finding || m_find.empty()) return;
    for (int line = 0; line < static_cast<int>(lines.size()); ++line) {
        const std::string& text = lines[Index(line)];
        for (auto from = text.begin(); (from = std::search(from, text.end(), m_find.begin(), m_find.end(), IsSameLetter)) != text.end(); from += static_cast<std::ptrdiff_t>(m_find.size()))
            m_matches.push_back({line, static_cast<int>(from - text.begin())});
    }
}

void CodeView::ReadUpTo(int line) {
    constexpr size_t kBetweenLooks = 64;
    const auto start = std::chrono::steady_clock::now();
    while (m_states.size() <= Index(line)) {
        LineState state = m_states.back();
        TokenizeLine(m_language, m_buffer.Lines()[m_states.size() - 1], state);
        m_states.push_back(state);
        if (m_states.size() % kBetweenLooks == 0 && std::chrono::steady_clock::now() - start > kReadTime) return;
    }
}

const std::vector<Token>& CodeView::TokensOf(int line) {
    const std::string& text = m_buffer.Lines()[Index(line)];
    if (Index(line) >= m_states.size()) { // not read yet, so without colors for a moment
        static std::vector<Token> plain;
        plain = {{0, static_cast<int>(text.size()), TokenKind::Text}};
        return plain;
    }
    const auto [slot, isNew] = m_tokens.try_emplace(line);
    LineState state = m_states[Index(line)];
    if (isNew) slot->second = TokenizeLine(m_language, text, state);
    return slot->second;
}

// ─── Input ──────────────────────────────────────────────────────────────────

void CodeView::HandleKeys(int page) {
    const ImGuiIO& io = ImGui::GetIO();
    if (HandleSuggestionKeys()) return;
    const bool ctrl = io.KeyCtrl, shift = io.KeyShift;
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (io.KeyAlt && !ctrl) {
        const Position before = m_buffer.cursor;
        if (pressed(ImGuiKey_UpArrow) && shift) m_buffer.DuplicateLines(), m_buffer.MoveTo(before, false);
        else if (pressed(ImGuiKey_UpArrow)) m_buffer.MoveLines(-1);
        if (pressed(ImGuiKey_DownArrow) && shift) m_buffer.DuplicateLines();
        else if (pressed(ImGuiKey_DownArrow)) m_buffer.MoveLines(1);
        return;
    }
    if (pressed(ImGuiKey_LeftArrow)) m_buffer.Move(ctrl ? Movement::WordLeft : Movement::Left, shift);
    if (pressed(ImGuiKey_RightArrow)) m_buffer.Move(ctrl ? Movement::WordRight : Movement::Right, shift);
    if (pressed(ImGuiKey_UpArrow) && !ctrl) m_buffer.Move(Movement::Up, shift);
    if (pressed(ImGuiKey_DownArrow) && !ctrl) m_buffer.Move(Movement::Down, shift);
    if (pressed(ImGuiKey_PageUp)) m_buffer.Move(Movement::PageUp, shift, page);
    if (pressed(ImGuiKey_PageDown)) m_buffer.Move(Movement::PageDown, shift, page);
    if (pressed(ImGuiKey_Home)) m_buffer.Move(ctrl ? Movement::Start : Movement::LineStart, shift);
    if (pressed(ImGuiKey_End)) m_buffer.Move(ctrl ? Movement::End : Movement::LineEnd, shift);
    if (pressed(ImGuiKey_Escape) && m_finding) CloseFind();
    if (pressed(ImGuiKey_F3)) Step(shift ? -1 : 1);
    HandleEditingKeys();
    if (ctrl && !io.KeyAlt) HandleClipboard(); // both together make letters on many keyboards
}

void CodeView::HandleEditingKeys() {
    const ImGuiIO& io = ImGui::GetIO();
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (!io.KeyCtrl && (pressed(ImGuiKey_Enter) || pressed(ImGuiKey_KeypadEnter))) m_buffer.NewLine();
    if (pressed(ImGuiKey_Backspace)) m_buffer.Erase(false, io.KeyCtrl), m_typed = !m_suggestions.empty();
    if (pressed(ImGuiKey_Delete)) m_buffer.Erase(true, io.KeyCtrl);
    if (!pressed(ImGuiKey_Tab) || io.KeyCtrl) return;
    if (io.KeyShift) m_buffer.Indent(true);
    else if (m_buffer.HasSelection() && m_buffer.SelectionStart().line != m_buffer.SelectionEnd().line) m_buffer.Indent(false);
    else m_buffer.Type(std::string(static_cast<size_t>(IndentSize() - m_buffer.cursor.column % IndentSize()), ' '));
}

void CodeView::HandleClipboard() {
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (pressed(ImGuiKey_A)) m_buffer.SelectAll();
    const bool cuts = pressed(ImGuiKey_X);
    if (cuts || pressed(ImGuiKey_C)) {
        const Position cursor = m_buffer.cursor, anchor = m_buffer.anchor;
        if (!m_buffer.HasSelection()) m_buffer.SelectLineAt(cursor.line);
        ImGui::SetClipboardText(m_buffer.SelectedText().c_str());
        if (cuts) m_buffer.Erase(false, false);
        else m_buffer.cursor = cursor, m_buffer.anchor = anchor;
    }
    if (pressed(ImGuiKey_V))
        if (const char* text = ImGui::GetClipboardText()) m_buffer.Replace(m_buffer.SelectionStart(), m_buffer.SelectionEnd(), text, "Paste");
    if (pressed(ImGuiKey_Slash) && m_language.lineComment) m_buffer.ToggleComment(m_language.lineComment);
    if (pressed(ImGuiKey_Space)) m_typed = true;
}

void CodeView::HandleText() {
    ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && !io.KeyAlt) return;
    for (const ImWchar letter : io.InputQueueCharacters) {
        if (letter < 32 || letter == 127) continue;
        char text[5] = {};
        ImTextCharToUtf8(text, letter);
        m_buffer.Type(text);
        m_typed = letter == '.' || letter == '_' || letter > 127 || std::isalnum(static_cast<int>(letter));
    }
    io.InputQueueCharacters.resize(0);
}

Position CodeView::At(const Layout& layout, ImVec2 mouse) const {
    const int line = std::clamp(layout.firstLine + static_cast<int>(std::floor((mouse.y - layout.origin.y) / layout.cell.y)), 0, static_cast<int>(m_buffer.Lines().size()) - 1);
    const std::string& text = m_buffer.Lines()[Index(line)];
    size_t column = 0;
    Skip(text, column, text.size(), std::max(0, static_cast<int>(std::lround((mouse.x - layout.origin.x) / layout.cell.x))));
    return {line, static_cast<int>(column)};
}

void CodeView::HandleMouse(const Layout& layout) {
    const ImVec2 mouse = ImGui::GetMousePos();
    const ImGuiWindow* window = ImGui::GetCurrentWindow();
    const bool isInside = ImGui::IsWindowHovered() && window->InnerRect.Contains(mouse);
    const bool isOverText = mouse.x > ImGui::GetWindowPos().x + layout.gutter - Px(6);
    if (isInside && isOverText) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    const Position at = At(layout, mouse);
    if (isInside && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        const int clicks = ImGui::GetMouseClickedCount(ImGuiMouseButton_Left);
        if (!isOverText || clicks == 3) m_buffer.SelectLineAt(at.line);
        else if (clicks == 2) m_buffer.SelectWordAt(at);
        else m_buffer.MoveTo(at, ImGui::GetIO().KeyShift);
        m_dragging = clicks == 1;
        m_suggestions.clear();
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_dragging = false;
    if (!m_dragging || !ImGui::IsMouseDragging(ImGuiMouseButton_Left)) return;
    m_buffer.MoveTo(at, true);
    if (!window->InnerRect.Contains(mouse)) m_followCursor = true;
}

// ─── Completion ─────────────────────────────────────────────────────────────

void CodeView::Suggest() {
    m_suggestions.clear();
    m_suggestion = 0;
    const std::string before = m_buffer.WordBeforeCursor();
    if (before.size() < 2 || !GetSettings().On("code.suggestions")) return;
    // Names of a library complete with their dots, words of the language and of the file by the part after the last one.
    const std::string last = before.substr(before.find_last_of('.') + 1);
    const auto starts = [](std::string_view word, std::string_view part) { return word.size() > part.size() && std::ranges::equal(word.substr(0, part.size()), part, IsSameLetter); };
    std::set<std::string_view> found;
    for (const auto* words : {&m_language.keywords, &m_language.controls, &m_language.constants, &m_language.types, &m_language.library})
        for (const std::string_view word : *words)
            if (starts(word, before) || (last.size() >= 2 && !word.contains('.') && starts(word, last))) found.insert(word);
    const std::vector<std::string>& lines = m_buffer.Lines();
    const int from = std::max(0, m_buffer.cursor.line - kWordsAround), to = std::min(static_cast<int>(lines.size()), m_buffer.cursor.line + kWordsAround);
    for (int line = from; line < to && last.size() >= 2; ++line) {
        const std::string_view text = lines[Index(line)];
        for (size_t start = 0; start < text.size();) {
            size_t end = start;
            while (end < text.size() && IsWordLetter(text[end])) ++end;
            if (end > start && starts(text.substr(start, end - start), last)) found.insert(text.substr(start, end - start));
            start = end + 1;
        }
    }
    for (const std::string_view word : found)
        if (m_suggestions.size() < kMaxSuggestions) m_suggestions.emplace_back(word);
}

void CodeView::Accept(const std::string& word) {
    const std::string before = m_buffer.WordBeforeCursor();
    const std::string part = word.find('.') == std::string::npos ? before.substr(before.find_last_of('.') + 1) : before;
    const Position end = m_buffer.cursor;
    m_buffer.Replace({end.line, end.column - static_cast<int>(part.size())}, end, word, "Complete " + word);
    m_suggestions.clear();
}

/// Returns true when the list used the key.
bool CodeView::HandleSuggestionKeys() {
    if (m_suggestions.empty()) return false;
    const int count = static_cast<int>(m_suggestions.size());
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) return m_suggestion = (m_suggestion + 1) % count, true;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) return m_suggestion = (m_suggestion + count - 1) % count, true;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) return m_suggestions.clear(), true;
    if (!ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::IsKeyPressed(ImGuiKey_Tab)) return false;
    Accept(std::string(m_suggestions[Index(m_suggestion)]));
    return true;
}

void CodeView::DrawSuggestions(ImVec2 below) {
    if (m_suggestions.empty()) return;
    ImGui::SetNextWindowPos(below);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(4), Px(4)));
    ImGui::Begin("##suggestions", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking |
                                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove);
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    std::string chosen;
    for (size_t i = 0; i < m_suggestions.size(); ++i) {
        const std::string& word = m_suggestions[i];
        const bool isLibrary = std::ranges::contains(m_language.library, word);
        const bool isKeyword = std::ranges::contains(m_language.keywords, word) || std::ranges::contains(m_language.controls, word);
        if (ImGui::Selectable(Labeled(isLibrary ? icon::kLibrary : isKeyword ? icon::kBraces : icon::kWholeWord, word).c_str(), static_cast<int>(i) == m_suggestion, 0, {Px(260), 0})) chosen = word;
    }
    ImGui::End();
    ImGui::PopStyleVar();
    if (chosen.empty()) return;
    Accept(chosen);
    m_wantsFocus = true;
}

// ─── Find ───────────────────────────────────────────────────────────────────

void CodeView::OpenFind(bool replace) {
    m_finding = m_focusFind = m_findChanged = true;
    m_replacing = replace;
    if (const std::string selected = m_buffer.SelectedText(); !selected.empty() && !selected.contains('\n')) m_find = selected;
}

void CodeView::CloseFind() {
    m_finding = false;
    m_findChanged = m_wantsFocus = true;
}

void CodeView::Step(int direction) {
    if (m_matches.empty()) return;
    const Position from = m_buffer.SelectionStart();
    const auto place = direction > 0 ? std::ranges::upper_bound(m_matches, from) : std::ranges::lower_bound(m_matches, from);
    size_t next = static_cast<size_t>(place - m_matches.begin());
    if (direction < 0) next = next ? next - 1 : m_matches.size() - 1;
    const Position match = m_matches[next == m_matches.size() ? 0 : next];
    m_buffer.MoveTo(match, false);
    m_buffer.MoveTo({match.line, match.column + static_cast<int>(m_find.size())}, true);
    m_centerLine = match.line;
}

size_t CodeView::CurrentMatch() const {
    const Position from = m_buffer.SelectionStart(), to = m_buffer.SelectionEnd();
    const auto found = std::ranges::lower_bound(m_matches, from);
    const bool isSelected = found != m_matches.end() && *found == from && to == Position{from.line, from.column + static_cast<int>(m_find.size())};
    return isSelected ? static_cast<size_t>(found - m_matches.begin()) + 1 : 0;
}

void CodeView::ReplaceMatch() {
    if (CurrentMatch()) m_buffer.Replace(m_buffer.SelectionStart(), m_buffer.SelectionEnd(), m_replace, "Replace " + m_find);
    Refresh();
    Step(0);
}

void CodeView::ReplaceAllMatches() {
    std::vector<std::string> lines = m_buffer.Lines();
    for (auto match = m_matches.rbegin(); match != m_matches.rend(); ++match) lines[Index(match->line)].replace(Index(match->column), m_find.size(), m_replace);
    std::string text;
    for (size_t i = 0; i < lines.size(); ++i) text += (i ? "\n" : "") + lines[i];
    m_buffer.ReplaceAll(text, "Replace " + m_find);
}

void CodeView::DrawReplace(float width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(metric::kAction + metric::kGap));
    ImGui::SetNextItemWidth(width);
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, false);
    ImGui::InputTextWithHint("##replace", "Replace", &m_replace);
    ImGui::PopItemFlag();
    if (ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter)) ReplaceMatch(), ImGui::SetKeyboardFocusHere(-1);
    ImGui::SameLine();
    if (IconButton("replace-one", icon::kCornerDownRight, "Replace  (Enter)", false, !m_matches.empty())) ReplaceMatch();
    ImGui::SameLine();
    if (IconButton("replace-all", icon::kRepeat, "Replace All", false, !m_matches.empty())) ReplaceAllMatches();
}

/// The box over the text, with its top right corner in `corner`.
void CodeView::DrawFind(ImVec2 corner, float room) {
    if (!m_finding) return;
    const float width = std::min(Px(kFindWidth), room), padding = Px(metric::kGap);
    const float height = Px(metric::kField) * (m_replacing ? 2 : 1) + padding * (m_replacing ? 3 : 2);
    ImGui::SetCursorScreenPos({corner.x - width, corner.y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, kWidget);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(padding, padding));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kSmallCorner));
    ImGui::BeginChild("##find", {width, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMove);
    {
        const FieldRow row;
        ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true); // Tab goes from one field to the other
        const float field = std::max(Px(60), width - Px(4 * (metric::kAction + metric::kGap) + 90));
        if (IconButton("toggle-replace", m_replacing ? icon::kChevronDown : icon::kChevronRight, "Toggle Replace")) m_replacing = !m_replacing;
        ImGui::SameLine();
        if (std::exchange(m_focusFind, false)) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(field);
        const std::string before = m_find;
        ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, false);
        const bool hasChanged = ImGui::InputTextWithHint("##text", "Find", &m_find);
        ImGui::PopItemFlag();
        const bool isActive = ImGui::IsItemFocused() || ImGui::IsItemDeactivated();
        if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_find = before; // Esc would bring back the text from when the field was entered
            CloseFind();
        } else if (hasChanged) {
            m_findChanged = true;
            Refresh();
            Step(0);
        }
        if (isActive && ImGui::IsKeyPressed(ImGuiKey_Enter)) Step(ImGui::GetIO().KeyShift ? -1 : 1), m_focusFind = true;
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        const size_t current = CurrentMatch();
        const std::string count = m_matches.empty() ? "No results" : std::format("{} of {}", current ? std::to_string(current) : "?", m_matches.size());
        Tinted(count.c_str(), m_matches.empty() && !m_find.empty() ? color::kRed : color::kMuted);
        ImGui::SameLine();
        AlignRight(Px(3 * metric::kAction + 2 * metric::kGap));
        if (IconButton("previous", icon::kArrowUp, "Previous Match  (Shift+Enter)", false, !m_matches.empty())) Step(-1);
        ImGui::SameLine();
        if (IconButton("next", icon::kArrowDown, "Next Match  (Enter)", false, !m_matches.empty())) Step(1);
        ImGui::SameLine();
        if (IconButton("close", icon::kX, "Close  (Escape)")) CloseFind();
        if (m_replacing) DrawReplace(field);
        ImGui::PopItemFlag();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

// ─── Drawing ────────────────────────────────────────────────────────────────

int CodeView::ColumnOf(Position place) const {
    const std::string& text = m_buffer.Lines()[Index(place.line)];
    int columns = 0;
    for (size_t at = 0; at < Index(place.column); ++at)
        if (!IsContinuation(text[at])) columns += ColumnsOf(text, at);
    return columns;
}

void CodeView::DrawSelection(const Layout& layout, Position from, Position to, ImU32 tint) const {
    for (int line = std::max(from.line, layout.firstLine); line <= std::min(to.line, layout.lastLine); ++line) {
        const int start = line == from.line ? ColumnOf(from) : 0;
        const int end = line == to.line ? ColumnOf(to) : ColumnOf({line, static_cast<int>(m_buffer.Lines()[Index(line)].size())}) + 1;
        const float y = layout.Top(line);
        ImGui::GetWindowDrawList()->AddRectFilled({layout.origin.x + static_cast<float>(start) * layout.cell.x, y}, {layout.origin.x + static_cast<float>(end) * layout.cell.x, y + layout.cell.y}, tint);
    }
}

/// Only the letters between the two sides of the window: a line can have millions of them.
void CodeView::DrawLine(const Layout& layout, int line) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const std::string& text = m_buffer.Lines()[Index(line)];
    const float top = layout.Top(line), y = top + (layout.cell.y - ImGui::GetFontSize()) * 0.5f;
    const int indent = static_cast<int>(std::min(text.find_first_not_of(' '), text.size()));
    for (int column = IndentSize(); column < std::min(indent, layout.lastColumn); column += IndentSize()) {
        const float guide = layout.origin.x + static_cast<float>(column) * layout.cell.x;
        draw->AddLine({guide, top}, {guide, top + layout.cell.y}, kGuide);
    }
    int column = 0;
    for (const Token& token : TokensOf(line)) {
        size_t at = Index(token.start);
        const size_t end = at + Index(token.length);
        column += Skip(text, at, end, layout.firstColumn - column);
        const size_t start = at;
        const float x = layout.origin.x + static_cast<float>(column) * layout.cell.x;
        column += Skip(text, at, end, layout.lastColumn - column);
        if (at > start) draw->AddText({x, y}, ColorOf(token.kind), text.data() + start, text.data() + at);
        if (column >= layout.lastColumn) return;
    }
}

/// Underlines the line and writes the message after it.
void CodeView::DrawProblem(const Layout& layout, const CodeProblem& problem) const {
    const int line = std::clamp(problem.line - 1, 0, static_cast<int>(m_buffer.Lines().size()) - 1);
    if (line < layout.firstLine || line > layout.lastLine) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const std::string& text = m_buffer.Lines()[Index(line)];
    const float x = layout.origin.x, top = layout.Top(line);
    const float from = x + static_cast<float>(std::min(text.find_first_not_of(' '), text.size())) * layout.cell.x;
    const float to = std::max(x + static_cast<float>(ColumnOf({line, static_cast<int>(text.size())})) * layout.cell.x, from + layout.cell.x * 2);
    const float step = Px(3), y = top + layout.cell.y - Px(2);
    for (float at = from; at < std::min(to, x + static_cast<float>(layout.lastColumn) * layout.cell.x); at += step * 2) {
        draw->AddLine({at, y}, {at + step, y - Px(2)}, color::kRed, Px(1));
        draw->AddLine({at + step, y - Px(2)}, {at + step * 2, y}, color::kRed, Px(1));
    }
    const float inset = (layout.cell.y - ImGui::GetFontSize()) * 0.5f;
    draw->AddText({to + layout.cell.x * 3, top + inset}, IM_COL32(200, 120, 115, 255), problem.text.c_str());
}

void CodeView::DrawText(const Layout& layout, const std::vector<CodeProblem>& problems, const CodeDiffMarks* diff) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 window = ImGui::GetWindowPos();
    const Position cursor = m_buffer.cursor;
    const float current = layout.Top(cursor.line);
    if (!m_buffer.HasSelection()) draw->AddRectFilled({window.x, current}, {window.x + ImGui::GetWindowWidth(), current + layout.cell.y}, kCurrentLine);
    for (auto match = std::ranges::lower_bound(m_matches, Position{layout.firstLine, 0}); match != m_matches.end() && match->line <= layout.lastLine; ++match)
        DrawSelection(layout, *match, {match->line, match->column + static_cast<int>(m_find.size())}, kMatch);
    if (m_buffer.HasSelection()) DrawSelection(layout, m_buffer.SelectionStart(), m_buffer.SelectionEnd(), kSelected);
    if (const Position pair = m_buffer.MatchingBracket(); pair != cursor) DrawSelection(layout, pair, {pair.line, pair.column + 1}, kBracket);
    for (int line = layout.firstLine; line <= layout.lastLine; ++line) DrawLine(layout, line);
    for (const CodeProblem& problem : problems) DrawProblem(layout, problem);
    if (const bool isBlinkOn = std::fmod(ImGui::GetTime() - m_blinkStart, 1.0) < 0.55; ImGui::IsWindowFocused() && isBlinkOn) {
        const float x = layout.origin.x + static_cast<float>(ColumnOf(cursor)) * layout.cell.x;
        draw->AddRectFilled({x, current + Px(2)}, {x + Px(2), current + layout.cell.y - Px(2)}, kCurrentNumber);
    }

    // The numbers stay in place when the text scrolls to the side.
    draw->AddRectFilled({window.x, window.y}, {window.x + layout.gutter - Px(6), window.y + ImGui::GetWindowHeight()}, color::kBackground);
    for (int line = layout.firstLine; line <= layout.lastLine; ++line) {
        const std::string number = std::to_string(line + 1);
        const bool isWrong = std::ranges::contains(problems, line + 1, &CodeProblem::line);
        const float x = window.x + layout.gutter - Px(18) - static_cast<float>(number.size()) * layout.cell.x;
        draw->AddText({x, layout.Top(line) + (layout.cell.y - ImGui::GetFontSize()) * 0.5f}, isWrong ? color::kRed : line == cursor.line ? kCurrentNumber : kLineNumber, number.c_str());
        if (diff && static_cast<size_t>(line) < diff->lines.size()) {
            const LineChange mark = diff->lines[static_cast<size_t>(line)];
            if (mark != LineChange::None) {
                const float barX = window.x + layout.gutter - Px(12);
                const float top = layout.Top(line);
                const ImU32 tint = mark == LineChange::Added ? color::kGreen : color::kBlue;
                draw->AddRectFilled({barX, top}, {barX + Px(3), top + layout.cell.y}, tint);
            }
        }
    }
    if (diff) {
        const float barX = window.x + layout.gutter - Px(12);
        for (const int after : diff->deletedAfter) {
            if (after < layout.firstLine - 1 || after > layout.lastLine) continue;
            const float y = after < 0 ? layout.Top(0) : layout.Top(after) + layout.cell.y;
            draw->AddTriangleFilled({barX, y - Px(3)}, {barX + Px(5), y}, {barX, y + Px(3)}, color::kRed);
        }
    }
}

/// The file in small. One that does not fit moves with the scroll, as in VS Code.
void CodeView::DrawMinimap(ImVec2 from, ImVec2 size, const std::vector<CodeProblem>& problems) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float step = Px(kMinimapLine), letter = Px(kMinimapLetter), lineHeight = LineHeight();
    const int count = static_cast<int>(m_buffer.Lines().size()), fits = std::max(1, static_cast<int>(size.y / step));
    const int first = count > fits && m_scrollMax > 0 ? static_cast<int>(std::min(m_scrollY / m_scrollMax, 1.0f) * static_cast<float>(count - fits)) : 0, last = std::min(count, first + fits + 1);
    const auto top = [&](float line) { return from.y + (line - static_cast<float>(first)) * step; };
    draw->AddRectFilled(from, {from.x + size.x, from.y + size.y}, color::kBackground);
    ImGui::PushClipRect(from, {from.x + size.x, from.y + size.y}, true);
    ReadUpTo(last - 1);
    const size_t columns = static_cast<size_t>(size.x / letter);
    for (int line = first; line < last; ++line) {
        const std::string& text = m_buffer.Lines()[Index(line)];
        for (const Token& token : TokensOf(line)) {
            const size_t end = std::min(Index(token.start + token.length), columns);
            for (size_t start = Index(token.start); start < end;) {
                const size_t word = std::min(text.find_first_not_of(' ', start), end), stop = std::min(text.find(' ', word), end);
                const ImVec2 at(from.x + Px(6) + static_cast<float>(word) * letter, top(static_cast<float>(line)));
                if (stop > word) draw->AddRectFilled(at, {at.x + static_cast<float>(stop - word) * letter, at.y + step * 0.6f}, (ColorOf(token.kind) & 0x00FFFFFF) | 0x90000000);
                start = stop;
            }
            if (end == columns) break;
        }
    }
    for (const CodeProblem& problem : problems) {
        const float y = top(static_cast<float>(problem.line - 1));
        draw->AddRectFilled({from.x, y}, {from.x + size.x, y + step}, IM_COL32(231, 148, 142, 120));
    }
    const float height = m_viewHeight / lineHeight * step, slider = top(m_scrollY / lineHeight), travel = std::min(size.y, static_cast<float>(count) * step) - height;
    ImGui::SetCursorScreenPos(from);
    ImGui::InvisibleButton("##minimap", size);
    const float mouse = ImGui::GetMousePos().y;
    if (ImGui::IsItemActivated()) {
        m_sliderStart = m_scrollY;
        if (mouse < slider || mouse > slider + height) m_sliderStart = std::clamp((static_cast<float>(first) + (mouse - from.y) / step) * lineHeight - m_viewHeight / 2, 0.0f, m_scrollMax), m_wantedLine = m_sliderStart / lineHeight;
    } else if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left) && travel > 0) {
        m_wantedLine = std::clamp(m_sliderStart + ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).y / travel * m_scrollMax, 0.0f, m_scrollMax) / lineHeight;
    }
    draw->AddRectFilled({from.x, slider}, {from.x + size.x, slider + height}, IM_COL32(255, 255, 255, ImGui::IsItemHovered() || ImGui::IsItemActive() ? 34 : 20));
    ImGui::PopClipRect();
}

void CodeView::HandleInput(int page) {
    if (ImGui::IsWindowFocused()) {
        ImGui::GetCurrentContext()->WantTextInputNextFrame = 1; // plain letters are text here, not shortcuts
        ImGui::SetNextFrameWantCaptureKeyboard(true);
        const int before = m_buffer.Revision();
        HandleKeys(page);
        HandleText();
        if (m_buffer.cursor != m_lastCursor || before != m_buffer.Revision()) {
            m_followCursor = true;
            m_blinkStart = ImGui::GetTime();
        }
        if (m_typed) Suggest();
        else if (m_buffer.cursor != m_lastCursor) m_suggestions.clear();
        m_typed = false;
    } else if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_suggestions.clear();
    }
}

/// Follows the cursor, or goes where Go to line, Find or the minimap asked. `cursorX` counts from the left of the text.
void CodeView::Scroll(const Layout& layout, float cursorX) {
    const float line = static_cast<float>(m_buffer.cursor.line) * layout.cell.y;
    if (m_centerLine >= 0) ImGui::SetScrollY(std::max(0.0f, static_cast<float>(m_centerLine) * layout.cell.y - m_viewHeight / 2));
    else if (m_wantedLine >= 0) ImGui::SetScrollY(m_wantedLine * layout.cell.y);
    else if (m_followCursor && line < ImGui::GetScrollY()) ImGui::SetScrollY(line);
    else if (m_followCursor && line + layout.cell.y * 2 > ImGui::GetScrollY() + m_viewHeight) ImGui::SetScrollY(line + layout.cell.y * 2 - m_viewHeight);
    if (m_followCursor || m_centerLine >= 0) {
        const float room = ImGui::GetWindowWidth() - layout.gutter - layout.cell.x * 4;
        if (cursorX < ImGui::GetScrollX()) ImGui::SetScrollX(cursorX);
        if (cursorX > ImGui::GetScrollX() + room) ImGui::SetScrollX(cursorX - room);
    }
    m_centerLine = -1;
    m_wantedLine = -1;
    m_followCursor = false;
}

float CodeView::LineHeight() { return ImFloor(Px(GetSettings().Number("code.text-size") * GetSettings().Number("code.line-height") / 100)); }

bool CodeView::Draw(const std::vector<CodeProblem>& problems, const char* run, const CodeDiffMarks* diff) {
    Refresh();
    const ImVec2 area = ImGui::GetContentRegionAvail(), corner = ImGui::GetCursorScreenPos();
    if (area.x < 1 || area.y < 1) return false;
    const float minimap = area.x > Px(500) && GetSettings().On("code.minimap") ? Px(kMinimapWidth) : 0;
    if (std::exchange(m_wantsFocus, false) || ImGui::IsWindowFocused()) ImGui::SetNextWindowFocus(); // a click beside the text leaves the keys to it
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kBackground);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##code", {area.x - minimap, area.y}, 0,
                      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_AlwaysVerticalScrollbar);
    PushText(GetFonts().mono, GetSettings().Number("code.text-size") / ImGui::GetStyle().FontScaleMain); // its own size, whatever the size of the rest
    const int count = static_cast<int>(m_buffer.Lines().size());
    const ImVec2 start = ImGui::GetCursorScreenPos(), window = ImGui::GetWindowPos();
    m_viewHeight = ImGui::GetWindowHeight();
    m_scrollY = ImGui::GetScrollY();
    m_scrollMax = ImGui::GetScrollMaxY();
    Layout layout;
    layout.cell = {ImGui::CalcTextSize("MMMMMMMMMM").x / 10, LineHeight()};
    layout.gutter = layout.cell.x * static_cast<float>(std::max<size_t>(std::to_string(count).size(), 3)) + Px(34);
    layout.firstLine = std::clamp(static_cast<int>(m_scrollY / layout.cell.y), 0, count - 1);
    // From the window and not from the start of the text, which is millions of pixels away in a long file.
    layout.origin = {start.x + layout.gutter, window.y + static_cast<float>(layout.firstLine) * layout.cell.y - m_scrollY};
    layout.firstColumn = static_cast<int>(ImGui::GetScrollX() / layout.cell.x);
    layout.lastColumn = layout.firstColumn + static_cast<int>(area.x / layout.cell.x) + 2;
    const int page = std::max(1, static_cast<int>(m_viewHeight / layout.cell.y) - 1);

    HandleInput(page);
    HandleMouse(layout);
    Refresh();
    m_lastCursor = m_buffer.cursor;

    const int lines = static_cast<int>(m_buffer.Lines().size()); // the keys may have changed it
    layout.firstLine = std::min(layout.firstLine, lines - 1);
    layout.lastLine = std::min(lines - 1, layout.firstLine + page + 2);
    const float cursorX = static_cast<float>(ColumnOf(m_buffer.cursor)) * layout.cell.x;
    Scroll(layout, cursorX);
    ReadUpTo(layout.lastLine);
    DrawText(layout, problems, diff);
    ImGui::Dummy({layout.gutter + static_cast<float>(m_longest + 8) * layout.cell.x, static_cast<float>(lines + 4) * layout.cell.y});
    const ImVec2 below(layout.origin.x + cursorX, layout.Top(m_buffer.cursor.line) + layout.cell.y + Px(2));
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (minimap > 0) DrawMinimap({corner.x + area.x - minimap, corner.y}, {minimap, area.y}, problems);

    ImVec2 free(corner.x + area.x - minimap - ImGui::GetStyle().ScrollbarSize - Px(metric::kGap), corner.y + Px(metric::kGap));
    bool runs = false;
    if (run) {
        const float side = Px(metric::kAction);
        ImGui::SetCursorScreenPos({free.x - side, free.y});
        ImGui::BeginChild("##run", {side, side}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
        runs = IconButton("run", icon::kPlay, run);
        ImGui::EndChild();
        free.x -= side + Px(metric::kGap);
    }
    DrawFind(free, free.x - corner.x);
    DrawSuggestions(below);
    return runs;
}

} // namespace next
