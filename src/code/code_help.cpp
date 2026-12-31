#include "code/code_help.h"
#include "code/code_view.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <imgui_internal.h>
#include <set>

namespace next {
namespace {

/// Words of the language and of the file, and the ones of a language server.
constexpr size_t kMostWords = 8;
constexpr size_t kMostServed = 50;
constexpr int kRowsShown = 10;
/// Lines above and below the cursor whose words are suggested.
constexpr int kWordsAround = 10000;
constexpr double kMouseRest = 0.35; // seconds over a word before somebody is asked about it

size_t Index(int value) { return static_cast<size_t>(value); }
size_t Index(CodeQuestion::Kind kind) { return static_cast<size_t>(kind); }
bool IsWordLetter(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_'; }
bool IsInWord(char letter) { return IsWordLetter(letter) || static_cast<unsigned char>(letter) >= 0x80; }
bool IsSameLetter(char a, char b) { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }
bool Begins(std::string_view word, std::string_view part) { return word.size() >= part.size() && std::ranges::equal(word.substr(0, part.size()), part, IsSameLetter); }

/// How well a word answers to the letters, 0 the best. Nothing when it does not have them in this order.
std::optional<int> RankOf(std::string_view word, std::string_view letters) {
    if (word == letters) return 0;
    if (word.starts_with(letters)) return 1;
    if (Begins(word, letters)) return 2;
    if (letters.size() < 2) return {}; // one letter is in too many words
    if (!std::ranges::search(word, letters, IsSameLetter).empty()) return 3;
    if (word.empty() || !IsSameLetter(word.front(), letters.front())) return {};
    auto at = letters.begin();
    for (const char letter : word)
        if (at != letters.end() && IsSameLetter(letter, *at)) ++at;
    return at == letters.end() ? std::optional(4) : std::nullopt;
}

const char* ImageOf(SuggestionKind kind) {
    switch (kind) {
    case SuggestionKind::Keyword: return icon::kBraces;
    case SuggestionKind::Library: return icon::kLibrary;
    case SuggestionKind::Function: return icon::kBox;
    case SuggestionKind::Type: return icon::kLayers;
    default: return icon::kWholeWord;
    }
}

/// A small window beside the cursor that takes no keys.
constexpr ImGuiWindowFlags kBeside = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove;

} // namespace

// ─── Questions ──────────────────────────────────────────────────────────────

void CodeView::Ask(CodeQuestion::Kind kind, Position at, std::string letter) {
    m_questions[Index(kind)] = CodeQuestion{kind, ++m_lastQuestion, m_buffer.Revision(), at, std::move(letter), ""};
    m_awaited[Index(kind)] = m_lastQuestion;
    m_askedFrame = ImGui::GetFrameCount();
}

bool CodeView::WaitsForHelp() const {
    return ImGui::GetFrameCount() <= m_askedFrame + 1 || (m_over && !m_isHoverAsked && ImGui::GetTime() - m_overSince < kMouseRest * 2);
}

std::vector<CodeQuestion> CodeView::TakeQuestions() {
    std::vector<CodeQuestion> all;
    for (std::optional<CodeQuestion>& each : m_questions)
        if (std::optional<CodeQuestion> question = std::exchange(each, {}); question && question->revision == m_buffer.Revision()) all.push_back(std::move(*question));
    return all;
}

/// Whether the answer is still wanted. It comes only once.
bool CodeView::TakeAwaited(CodeQuestion::Kind kind, int number) { return m_awaited[Index(kind)] == number && (m_awaited[Index(kind)] = 0, true); }

void CodeView::OfferSuggestions(int number, std::vector<Suggestion> words, bool isWhole) {
    if (!TakeAwaited(CodeQuestion::Kind::Suggestions, number)) return;
    m_served = {std::move(words), WordStart(), isWhole};
    Join();
}

void CodeView::OfferHover(int number, std::string text) {
    if (TakeAwaited(CodeQuestion::Kind::Hover, number)) m_hover = std::move(text);
}

void CodeView::OfferSignature(int number, std::optional<CodeSignature> signature) {
    if (TakeAwaited(CodeQuestion::Kind::Signature, number)) m_signature = std::move(signature);
}

// ─── Completion ─────────────────────────────────────────────────────────────

/// Where the name begins that ends at the cursor, after its last dot.
Position CodeView::WordStart() const {
    const std::string before = m_buffer.WordBeforeCursor();
    return {m_buffer.cursor.line, m_buffer.cursor.column - static_cast<int>(before.size() - (before.find_last_of('.') + 1))};
}

void CodeView::CloseSuggestions() {
    m_suggestions.clear();
    m_served = {};
    m_known.clear();
    m_suggestion = 0;
    m_hasChosen = false;
    m_questions[Index(CodeQuestion::Kind::Suggestions)].reset();
    m_awaited[Index(CodeQuestion::Kind::Suggestions)] = 0;
}

void CodeView::CloseSignature() {
    m_signature.reset();
    m_questions[Index(CodeQuestion::Kind::Signature)].reset();
    m_awaited[Index(CodeQuestion::Kind::Signature)] = 0;
}

/// After the keys of a frame, with what they typed.
void CodeView::FollowTyping(bool hasMoved) {
    const bool hasChanged = std::exchange(m_helpRevision, m_buffer.Revision()) != m_buffer.Revision();
    const std::string letter = std::exchange(m_letter, {});
    if (!GetSettings().On("code.suggestions")) {
        if (!m_suggestions.empty() || m_signature) CloseSuggestions(), CloseSignature();
        m_typed = false;
        return;
    }
    if (std::exchange(m_typed, false)) Suggest(letter);
    else if (hasMoved || hasChanged) {
        CloseSuggestions();
        if (!letter.empty()) Ask(CodeQuestion::Kind::Suggestions, m_buffer.cursor, letter); // some languages have more signs than the dot
    }
    const bool goesOn = m_signature || m_awaited[Index(CodeQuestion::Kind::Signature)];
    if (!letter.empty() || (goesOn && (hasMoved || hasChanged))) Ask(CodeQuestion::Kind::Signature, m_buffer.cursor, goesOn ? "" : letter);
}

/// The words that the editor knows by itself.
void CodeView::FindKnown() {
    m_known.clear();
    const std::string before = m_buffer.WordBeforeCursor();
    if (before.size() < 2) return;
    // Names of a library complete with their dots, words of the language and of the file by the part after the last one.
    const std::string last = before.substr(before.find_last_of('.') + 1);
    const auto starts = [](std::string_view word, std::string_view part) { return word.size() > part.size() && Begins(word, part); };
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
    for (const std::string_view word : found) {
        if (m_known.size() == kMostWords) break;
        const bool isLibrary = std::ranges::contains(m_language.library, word), isKeyword = std::ranges::contains(m_language.keywords, word) || std::ranges::contains(m_language.controls, word);
        const std::string text(word);
        m_known.push_back({text, text, "", text, isLibrary ? SuggestionKind::Library : isKeyword ? SuggestionKind::Keyword : SuggestionKind::Word, {}, {}});
    }
}

void CodeView::Suggest(const std::string& letter) {
    const Position start = WordStart();
    const std::string before = m_buffer.WordBeforeCursor();
    if (m_served.start != start) m_served = {}, m_hasChosen = false;
    FindKnown();
    const bool isNumber = !before.empty() && std::isdigit(static_cast<unsigned char>(before.front()));
    const bool isAsked = m_wantsSuggestions || (m_buffer.cursor > start) || letter == "."; // and not when Backspace took the last letter
    const bool isKnown = m_served.isWhole && !m_served.words.empty() && !m_wantsSuggestions;
    if (isAsked && !isNumber && !isKnown) Ask(CodeQuestion::Kind::Suggestions, m_buffer.cursor, m_wantsSuggestions ? "" : letter);
    m_wantsSuggestions = false;
    Join();
}

/// The list: what the server says, the best first, and then the words of the editor that it did not say. A choice of the person stays.
void CodeView::Join() {
    const std::string chosen = m_hasChosen && !m_suggestions.empty() ? m_suggestions[Index(m_suggestion)].label : "";
    const std::string letters = m_buffer.TextBetween(WordStart(), m_buffer.cursor);
    std::vector<std::pair<int, const Suggestion*>> ranked;
    for (const Suggestion& word : m_served.words) {
        std::optional<int> rank = word.from ? RankOf(word.filter, m_buffer.TextBetween(*word.from, m_buffer.cursor)) : std::nullopt;
        if (!rank) rank = RankOf(word.filter, letters);
        if (rank) ranked.emplace_back(*rank, &word);
    }
    std::ranges::stable_sort(ranked, {}, &std::pair<int, const Suggestion*>::first);
    m_suggestions.clear();
    for (const auto& [rank, word] : ranked) {
        if (m_suggestions.size() == kMostServed) break;
        m_suggestions.push_back(*word);
    }
    for (const Suggestion& word : m_known)
        if (!std::ranges::contains(m_suggestions, word.text, &Suggestion::text)) m_suggestions.push_back(word);
    const auto kept = std::ranges::find(m_suggestions, chosen, &Suggestion::label);
    m_hasChosen = !chosen.empty() && kept != m_suggestions.end();
    m_suggestion = m_hasChosen ? static_cast<int>(kept - m_suggestions.begin()) : 0;
}

/// What of the text at the cursor a suggestion takes the place of.
std::string CodeView::Replaced(const Suggestion& word) const {
    if (word.from) return m_buffer.TextBetween(*word.from, m_buffer.cursor);
    const std::string before = m_buffer.WordBeforeCursor();
    return word.text.contains('.') ? before : before.substr(before.find_last_of('.') + 1);
}

void CodeView::Accept(const Suggestion& word) {
    const std::string part = Replaced(word), label = "Complete " + word.label;
    const int size = static_cast<int>(part.size());
    std::vector<TextChange> changes;
    for (const TextChange& each : word.more)
        if (each.to.line != m_buffer.cursor.line && each.from.line != m_buffer.cursor.line) changes.push_back(each); // this line is another one by now
    if (changes.empty()) {
        m_buffer.ForEach([&] {
            const Position end = m_buffer.cursor;
            if (m_buffer.TextBetween({end.line, 0}, end).ends_with(part)) m_buffer.Replace({end.line, end.column - size}, end, word.text, label);
        });
    } else {
        for (const Caret& caret : m_buffer.Carets())
            if (m_buffer.TextBetween({caret.cursor.line, 0}, caret.cursor).ends_with(part)) changes.push_back({{caret.cursor.line, caret.cursor.column - size}, caret.cursor, word.text});
        m_buffer.ReplaceMany(std::move(changes), label);
    }
    CloseSuggestions();
    m_helpRevision = m_buffer.Revision();
}

/// Returns true when the list used the key.
bool CodeView::HandleSuggestionKeys() {
    const auto pressed = [](ImGuiKey key) { return ImGui::IsKeyPressed(key); };
    if (pressed(ImGuiKey_Escape)) { // also what did not come yet
        const bool hadAny = !m_suggestions.empty() || m_signature;
        CloseSuggestions(), CloseSignature();
        return hadAny;
    }
    if (m_suggestions.empty() || m_shownFrame < ImGui::GetFrameCount() - 1) return false; // no key for what the person does not see
    const int count = static_cast<int>(m_suggestions.size());
    const int step = pressed(ImGuiKey_DownArrow) ? 1 : pressed(ImGuiKey_UpArrow) ? count - 1 : 0;
    if (step) return m_suggestion = (m_suggestion + step) % count, m_hasChosen = m_scrollsToChosen = true;
    if ((!pressed(ImGuiKey_Enter) && !pressed(ImGuiKey_Tab)) || ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl) return false;
    const Suggestion& chosen = m_suggestions[Index(m_suggestion)];
    if (chosen.more.empty() && chosen.text == Replaced(chosen)) return CloseSuggestions(), false; // the word is written already, so the key is for the text
    Accept(Suggestion(chosen)); // a copy, as the list closes
    return true;
}

/// The list goes over the line when it has no room under it.
void CodeView::DrawSuggestions(ImVec2 below) {
    m_isListAbove = false;
    if (m_suggestions.empty()) return;
    m_shownFrame = ImGui::GetFrameCount();
    const float gap = Px(16), padding = Px(4), row = ImGui::GetTextLineHeightWithSpacing();
    float width = Px(260);
    for (const Suggestion& word : m_suggestions) width = std::max(width, ImGui::CalcTextSize(Labeled(ImageOf(word.kind), word.label).c_str()).x + (word.detail.empty() ? 0 : gap + ImGui::CalcTextSize(word.detail.c_str()).x));
    width = std::min(width, Px(560));
    const float height = row * static_cast<float>(std::min(static_cast<int>(m_suggestions.size()), kRowsShown)) + padding * 2;
    const ImGuiViewport* screen = ImGui::GetWindowViewport();
    const float above = below.y - Px(4) - LineHeight() - height;
    m_isListAbove = below.y + height > screen->Pos.y + screen->Size.y && above > screen->Pos.y;
    ImGui::SetNextWindowPos({std::max(screen->Pos.x, std::min(below.x, screen->Pos.x + screen->Size.x - width - padding * 3)), m_isListAbove ? above : below.y});
    ImGui::SetNextWindowSizeConstraints({0, 0}, {FLT_MAX, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    ImGui::Begin("##suggestions", nullptr, kBeside);
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    std::optional<Suggestion> chosen;
    for (size_t i = 0; i < m_suggestions.size(); ++i) {
        const Suggestion& word = m_suggestions[i];
        const std::string label = Labeled(ImageOf(word.kind), word.label);
        ImGui::PushID(static_cast<int>(i));
        // With the press and not after it: the text has lost the keys then, and the list is gone.
        if (ImGui::Selectable("##word", static_cast<int>(i) == m_suggestion, ImGuiSelectableFlags_SelectOnClick, {width, 0})) chosen = word;
        NameItem(word.label);
        const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
        if (static_cast<int>(i) == m_suggestion && std::exchange(m_scrollsToChosen, false)) ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleEdgeY);
        const float left = from.x + ImGui::GetStyle().ItemSpacing.x * 0.5f, right = to.x - ImGui::GetStyle().ItemSpacing.x * 0.5f, top = from.y + (to.y - from.y - ImGui::GetFontSize()) * 0.5f;
        const ImVec2 size = ImGui::CalcTextSize(label.c_str()), detail = ImGui::CalcTextSize(word.detail.c_str());
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {left, top}, {right, to.y}, right, label.c_str(), nullptr, &size);
        if (const float start = std::max(left + size.x + gap, right - detail.x); detail.x > 0 && start + std::min(detail.x, gap) <= right) {
            ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
            ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {start, top}, {right, to.y}, right, word.detail.c_str(), nullptr, &detail);
            ImGui::PopStyleColor();
        }
        ImGui::PopID();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    if (!chosen) return;
    Accept(*chosen);
    m_wantsFocus = true;
}

/// How the function at the cursor is called, over its line, or under it when the list is there.
void CodeView::DrawSignature(ImVec2 below) {
    if (!m_signature) return;
    const std::string& text = m_signature->text;
    const float most = Px(640), padding = Px(6), height = ImGui::GetTextLineHeight() + padding * 2;
    size_t first = 0; // a long one begins with the parameter that is typed now
    if (m_signature->to > m_signature->from && ImGui::CalcTextSize(text.c_str(), text.c_str() + m_signature->to).x > most) first = m_signature->from;
    const float width = std::min(most, ImGui::CalcTextSize(first > 0 ? "... " : "").x + ImGui::CalcTextSize(text.c_str() + first, text.c_str() + text.size()).x) + padding * 2;
    const ImGuiViewport* screen = ImGui::GetWindowViewport();
    ImGui::SetNextWindowPos({std::max(screen->Pos.x, std::min(below.x, screen->Pos.x + screen->Size.x - width - padding)), m_isListAbove ? below.y : below.y - Px(4) - LineHeight() - height});
    ImGui::SetNextWindowSizeConstraints({0, 0}, {most + padding * 2, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    ImGui::Begin("##signature", nullptr, kBeside | ImGuiWindowFlags_NoInputs);
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    const auto part = [&](size_t from, size_t to, ImU32 tint) {
        if (from >= to) return;
        ImGui::PushStyleColor(ImGuiCol_Text, tint);
        ImGui::TextUnformatted(text.c_str() + from, text.c_str() + to);
        ImGui::PopStyleColor();
        ImGui::SameLine(0, 0);
    };
    if (first > 0) Muted("... "), ImGui::SameLine(0, 0);
    part(first, m_signature->from, color::kMuted);
    part(m_signature->from, m_signature->to, color::kBlue);
    part(m_signature->to, text.size(), color::kMuted);
    ImGui::NewLine();
    ImGui::End();
    ImGui::PopStyleVar();
}

// ─── Mouse ──────────────────────────────────────────────────────────────────

/// The word under the mouse, nothing beside the letters.
std::optional<TextBuffer::Part> CodeView::WordUnder(const Row& row, float columns) const {
    if (columns < static_cast<float>(row.hang) || columns >= static_cast<float>(ColumnsTo(row, row.end))) return {};
    const std::string& line = m_buffer.Lines()[Index(row.line)];
    int from = PlaceIn(row, static_cast<int>(columns)).column, to = from;
    while (from > 0 && IsInWord(line[Index(from - 1)])) --from;
    while (to < static_cast<int>(line.size()) && IsInWord(line[Index(to)])) ++to;
    if (from == to) return {};
    return TextBuffer::Part{{row.line, from}, {row.line, to}};
}

/// Asks about the word where the mouse rests. A mouse that did not move since the last change says nothing: the text came to it.
void CodeView::FollowMouse(std::optional<TextBuffer::Part> under) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool hasMovedMouse = io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || !ImGui::IsMousePosValid(&io.MousePosPrev); // it comes in from outside
    const bool isOld = m_overRevision != m_buffer.Revision() || m_overCursor != m_buffer.cursor;
    const bool isSame = under && m_over && under->from == m_over->from && under->to == m_over->to;
    if (isSame && !isOld) {
        if (!m_isHoverAsked && m_suggestions.empty() && !m_dragging && ImGui::GetTime() - m_overSince >= kMouseRest) m_isHoverAsked = true, Ask(CodeQuestion::Kind::Hover, m_over->from, "");
        return;
    }
    m_over = under && hasMovedMouse ? under : std::nullopt;
    m_overRevision = m_buffer.Revision(), m_overCursor = m_buffer.cursor;
    m_overSince = ImGui::GetTime();
    m_isHoverAsked = false;
    m_hover.clear();
    m_awaited[Index(CodeQuestion::Kind::Hover)] = 0;
}

/// Whether a click would go to where the name under the mouse is from.
bool CodeView::GoesByClick() const {
    const ImGuiIO& io = ImGui::GetIO();
    return Helps(CodeQuestion::Kind::Definition) && m_over && io.KeyCtrl && !io.KeyAlt && !io.KeyShift && !m_dragging;
}

void CodeView::DrawHover(const Layout& layout) const {
    if (!m_over) return;
    if (GoesByClick())
        for (const Row& row : layout.rows) {
            if (row.line != m_over->from.line || m_over->from.column >= row.end || m_over->to.column <= row.start) continue;
            const float x = layout.origin.x, y = layout.Top(row.number) + layout.cell.y - Px(3);
            const float from = x + static_cast<float>(ColumnsTo(row, std::max(m_over->from.column, row.start))) * layout.cell.x, to = x + static_cast<float>(ColumnsTo(row, std::min(m_over->to.column, row.end))) * layout.cell.x;
            ImGui::GetWindowDrawList()->AddLine({from, y}, {to, y}, color::kBlue, Px(1));
        }
    if (m_hover.empty() || !m_suggestions.empty()) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(8), Px(6))); // the one of the text is 0
    ImGui::BeginTooltip();
    if (const ImGuiWindow* window = ImGui::GetCurrentWindow(); window->DC.CursorPos.y > window->DC.CursorStartPos.y) ImGui::Separator(); // the text of a problem is there
    ImGui::PushTextWrapPos(Px(640));
    ImGui::TextUnformatted(m_hover.c_str(), m_hover.c_str() + m_hover.size());
    NameItem(m_hover);
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    ImGui::PopStyleVar();
}

std::string CodeView::HelpState() const {
    std::string words;
    for (const Suggestion& word : m_suggestions) words += (words.empty() ? "" : ",") + Quoted(word.label);
    const std::string parameter = m_signature ? m_signature->text.substr(m_signature->from, m_signature->to - m_signature->from) : "";
    return "\"words\":[" + words + "],\"word\":" + Quoted(m_suggestions.empty() ? "" : m_suggestions[Index(m_suggestion)].label) + ",\"hover\":" + Quoted(m_hover) + ",\"signature\":" + Quoted(m_signature ? m_signature->text : "") +
           ",\"parameter\":" + Quoted(parameter) + ",\"goesToDefinitions\":" + (Helps(CodeQuestion::Kind::Definition) ? "true" : "false");
}

} // namespace next
