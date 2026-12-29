#include "code/editor_preview.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "app/commands.h"
#include "code/editor_code.h"
#include "code/editor_picture.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/places.h"
#include "platform/programs.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <set>

namespace next {
namespace {

namespace fs = std::filesystem;

/// The page, wide enough for about 100 letters in a line.
constexpr float kMostWide = 800, kMargin = 28, kAbove = 20, kBelow = 80;
/// A longer text is read outside of the window, so that typing never waits for it.
constexpr size_t kLongText = 64 * 1024;
/// For measuring blocks out of sight, in each frame.
constexpr std::chrono::microseconds kMeasuring{2000};
constexpr double kLookEvery = 1;
constexpr float kKeyStep = 40;
/// Frames until the page rests in a place that was asked for.
constexpr int kSettling = 3;

MarkLook PageLook() {
    MarkLook look;
    look.text = 15;
    look.headings = {28, 22, 18, 16, 15, 14};
    look.between = 14, look.betweenItems = 5, look.beforeHeading = 24;
    look.listIndent = 26, look.quoteIndent = 16;
    look.hasTitleLines = look.joinsQuotes = true;
    return look;
}

bool IsSlash(char letter) { return letter == '/' || letter == '\\'; }
bool IsOnTheWeb(std::string_view address) { return address.starts_with("https://") || address.starts_with("http://"); }

/// "%20" as the letter that it means.
std::string Decoded(std::string_view text) {
    std::string plain;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned int letter = 0;
        const char* const digits = text.data() + i + 1;
        if (text[i] == '%' && i + 2 < text.size() && std::from_chars(digits, digits + 2, letter, 16).ptr == digits + 2) plain += static_cast<char>(letter), i += 2;
        else plain += text[i];
    }
    return plain;
}

std::string PlainText(const MarkText& text) {
    std::string plain;
    for (const MarkSpan& span : text) plain += span.text;
    return plain;
}

/// The name that GitHub gives to a title for the links to it: "What it does" is "what-it-does".
std::string AnchorOf(std::string_view title) {
    std::string name;
    for (size_t i = 0; i < title.size(); ++i) {
        const unsigned char letter = static_cast<unsigned char>(title[i]);
        if (letter == ' ') name += '-';
        else if (letter < 0x80 && (std::isalnum(letter) || letter == '-' || letter == '_')) name += static_cast<char>(std::tolower(letter));
        else if (letter == 0xE2) i += 2; // signs, such as the long dash
        else if (letter >= 0xF0) i += 3; // small pictures
        else if (letter >= 0x80) name += title[i];
        // The capital letters with accents are 32 before the small ones.
        if (letter == 0xC3 && i + 1 < title.size()) {
            const unsigned char accent = static_cast<unsigned char>(title[++i]);
            name += static_cast<char>(accent <= 0x9E && accent != 0x97 ? accent + 0x20 : accent);
        }
    }
    return name;
}

/// The editor of the file in its tab, null when no tab has it or nobody looked at it yet.
std::shared_ptr<Editor> EditorOfFile(const App& app, const std::string& path) {
    const auto found = std::ranges::find(app.documents, path, &Document::path);
    return found == app.documents.end() ? nullptr : found->editor;
}

} // namespace

PreviewEditor::PreviewEditor(std::string path) : m_path(std::move(path)), m_look(PageLook()) {}

void PreviewEditor::BeginFrame(App&, float) {
    if (ImGui::GetFrameCount() > m_lastActive + 1) m_wantsFocus = true; // the document has just come to the front
    m_lastActive = ImGui::GetFrameCount();
}

// ─── The text ───────────────────────────────────────────────────────────────

void PreviewEditor::ReadText(App& app, const std::shared_ptr<Editor>& editor) {
    if (std::optional<MarkFile> read = m_reading.Take()) Take(std::move(*read));
    const bool isLate = m_isStale && !m_reading.IsWorking();
    CodeEditor* code = dynamic_cast<CodeEditor*>(editor.get());
    if (code && code->CanSave()) {
        code->FollowFile(app); // only the document in front does it by itself
        if (!isLate && m_editor.lock() == editor && m_revision == code->Buffer().Revision()) return;
        m_editor = editor, m_revision = code->Buffer().Revision();
        m_isFromDisk = m_isMissing = false;
        return Read(code->Buffer().Text());
    }
    if (!isLate && m_isFromDisk && !m_isMissing && !m_disk.HasChanged(ImGui::GetTime())) return;
    const fs::path file = app.Resolve(m_path);
    std::error_code problem;
    m_editor.reset(), m_isFromDisk = true;
    m_isMissing = !fs::is_regular_file(file, problem);
    if (m_isMissing) return;
    m_disk.Open(file);
    Read(m_disk.Text());
}

void PreviewEditor::Read(std::string text) {
    m_isStale = m_reading.IsWorking(); // that one is shown first, so that the page follows somebody who does not stop typing
    if (m_isStale) return;
    if (text.size() < kLongText) return Take(ReadMarkdownFile(text));
    m_reading.Start([text = std::move(text)] { return ReadMarkdownFile(text); });
}

void PreviewEditor::Take(MarkFile file) {
    const std::vector<MarkBlock>&old = m_file.blocks, &now = file.blocks;
    const size_t both = std::min(old.size(), now.size());
    std::vector<Shown> shown(now.size());
    size_t first = 0, last = 0;
    while (first < both && old[first] == now[first]) shown[first] = std::move(m_shown[first]), ++first;
    while (last < both - first && old[old.size() - 1 - last] == now[now.size() - 1 - last]) shown[now.size() - 1 - last] = std::move(m_shown[old.size() - 1 - last]), ++last;
    for (size_t i = first; i < now.size() - last; ++i) {
        // Typing inside of a block keeps the others in their places, and what the person opened stays open.
        const bool isKnown = old.size() == now.size() && old[i].kind == now[i].kind;
        shown[i].height = isKnown ? m_shown[i].height : 0;
        shown[i].state.isOpen = isKnown ? m_shown[i].state.isOpen : now[i].isOpen;
    }
    if (const size_t after = now.size() - last; after < now.size()) shown[after].isMeasured = false; // the space above it may be another one
    if (first + last < std::max(old.size(), now.size())) m_page.Clear();
    m_file = std::move(file), m_shown = std::move(shown);
    if (!m_leads) m_codeLine = -1; // the code has its lines in other places now
}

// ─── Places ─────────────────────────────────────────────────────────────────

float PreviewEditor::LineAt(float y) const {
    if (m_rows.empty()) return 0;
    const auto next = std::ranges::upper_bound(m_rows, y, {}, &Row::top);
    const auto lineOf = [&](auto row) { return row == m_rows.end() ? static_cast<float>(m_file.count) : static_cast<float>(m_file.lines[row->block]); };
    const float from = next == m_rows.begin() ? 0 : (next - 1)->top, to = next == m_rows.end() ? m_height : next->top;
    const float line = next == m_rows.begin() ? 0 : lineOf(next - 1);
    return line + (lineOf(next) - line) * std::clamp((y - from) / std::max(to - from, 1.0f), 0.0f, 1.0f);
}

float PreviewEditor::PlaceOf(float line) const {
    if (m_rows.empty() || line <= 0) return 0;
    const auto lineOf = [&](const Row& row) { return static_cast<float>(m_file.lines[row.block]); };
    const auto next = std::ranges::upper_bound(m_rows, line, {}, lineOf);
    const float fromLine = next == m_rows.begin() ? 0 : lineOf(*(next - 1)), toLine = next == m_rows.end() ? static_cast<float>(m_file.count) : lineOf(*next);
    const float from = next == m_rows.begin() ? 0 : (next - 1)->top, to = next == m_rows.end() ? m_height : next->top;
    return from + (to - from) * std::clamp((line - fromLine) / std::max(toLine - fromLine, 1.0f), 0.0f, 1.0f);
}

bool PreviewEditor::IsMeasuredTo(float y) const {
    return std::ranges::all_of(m_rows, [&](const Row& row) { return row.top > y || m_shown[row.block].isMeasured || m_file.blocks[row.block].kind == MarkBlock::Kind::Code; });
}

int PreviewEditor::LineUnder(float y) const {
    const auto next = std::ranges::upper_bound(m_rows, y, {}, &Row::top);
    if (next == m_rows.begin()) return 1;
    const Row& row = *(next - 1);
    const MarkBlock& block = m_file.blocks[row.block];
    const Shown& shown = m_shown[row.block];
    const int first = m_file.lines[row.block], last = m_file.ends[row.block], count = last - first + 1;
    const float space = SpaceAbove(m_look, next - 1 == m_rows.begin() ? nullptr : &m_file.blocks[(next - 2)->block], block);
    float inside = std::max(y - row.top - space, 0.0f);
    int line = 0;
    if (block.kind == MarkBlock::Kind::Code) {
        line = static_cast<int>((inside - Px(kCodePadding)) / ReadingLine()) + (count > static_cast<int>(block.lines.size()) ? 1 : 0); // after the fence
    } else if (block.kind == MarkBlock::Kind::Table && count == static_cast<int>(block.rows.size()) + 1 && shown.state.heights.size() == block.rows.size()) {
        size_t at = 0;
        while (at + 1 < block.rows.size() && inside >= shown.state.heights[at]) inside -= shown.state.heights[at++];
        line = static_cast<int>(at) + (at ? 1 : 0); // after the line under the head
    } else {
        line = static_cast<int>(static_cast<float>(count) * inside / std::max(shown.height - space, 1.0f));
    }
    return 1 + std::clamp(first + line, first, last);
}

float PreviewEditor::ScrollWith(CodeEditor* code) {
    const float scroll = ImGui::GetScrollY();
    if (ImGui::GetIO().MouseWheel != 0 || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) m_leads = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    else if (PressedKeys() != ImGuiKey_None) m_leads = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    float target = -1;
    if (m_wantedLine >= 0) {
        const bool isMoved = m_leads && (ImGui::GetIO().MouseWheel != 0 || ImGui::IsMouseClicked(ImGuiMouseButton_Left) || PressedKeys() != ImGuiKey_None);
        if (!m_reading.IsWorking() && !m_rows.empty()) {
            target = PlaceOf(m_wantedLine);
            const bool isThere = ++m_held > kSettling && std::abs(std::min(target, ImGui::GetScrollMaxY()) - scroll) < 1 && IsMeasuredTo(target);
            if (isThere && code && m_leads) code->ScrollTo(m_wantedLine);
            if (isThere || (isMoved && m_held > 1)) target = m_wantedLine = -1, m_held = 0;
        }
    } else if (code && m_leads) {
        if (scroll != m_scroll && m_settling == 0) code->ScrollTo(LineAt(scroll));
    } else if (code && code->FirstLine() != m_codeLine && !m_rows.empty()) {
        target = PlaceOf(code->FirstLine());
    }
    if (code) m_codeLine = code->FirstLine();
    m_settling = target >= 0 ? kSettling : std::max(m_settling - 1, 0);
    m_scroll = scroll;
    m_firstLine = LineAt(scroll);
    return target >= 0 ? target : scroll;
}

// ─── Links and pictures ─────────────────────────────────────────────────────

fs::path PreviewEditor::FileOf(const App& app, std::string address) const {
    const bool isWhole = address.starts_with("file:///");
    if (isWhole) address.erase(0, kFileStart.size());
    // A name of another computer is not asked for either: Windows would send who the person is with it.
    if (address.empty() || address.contains("://") || address.starts_with("data:") || (address.size() > 1 && IsSlash(address[0]) && IsSlash(address[1]))) return {};
    if (IsSlash(address[0]) && !(isWhole && PathFrom(address).is_absolute())) return app.Resolve(address.substr(1)); // from the open folder, as GitHub does
    return (app.Resolve(m_path).parent_path() / PathFrom(address)).lexically_normal();
}

const Picture* PreviewEditor::PictureOf(App& app, const std::string& address) {
    PictureFile& picture = m_pictures[address];
    if (!picture.isThere && ImGui::GetTime() >= picture.nextLook) {
        picture.nextLook = ImGui::GetTime() + kLookEvery;
        picture.file = FileOf(app, Decoded(address.substr(0, address.find_first_of("?#"))));
        std::error_code problem;
        picture.isThere = !picture.file.empty() && fs::is_regular_file(picture.file, problem);
    }
    return picture.isThere ? app.host.Load(picture.file) : nullptr;
}

void PreviewEditor::GoToTitle(App& app, const std::string& name) {
    if (!FindTitle(AnchorOf(name))) app.Notify(LogLevel::Warning, "Preview", "There is no title for #" + name);
}

bool PreviewEditor::FindTitle(const std::string& name) {
    std::map<std::string, int> times;
    for (size_t i = 0; i < m_file.blocks.size(); ++i) {
        if (m_file.blocks[i].kind != MarkBlock::Kind::Heading) continue;
        const std::string anchor = AnchorOf(PlainText(m_file.blocks[i].text));
        const int before = times[anchor]++; // the second one with the same title has "-1"
        if ((before ? std::format("{}-{}", anchor, before) : anchor) != name) continue;
        for (size_t at = i; m_file.blocks[at].details;) at -= static_cast<size_t>(m_file.blocks[at].details), m_shown[at].state.isOpen = true;
        ScrollTo(static_cast<float>(m_file.lines[i]));
        m_leads = true, m_held = 0;
        return true;
    }
    return false;
}

void PreviewEditor::Open(App& app, const std::string& link) {
    m_pressed = link;
    if (IsOnTheWeb(link)) return OpenLink(app, link);
    const size_t mark = std::min(link.find('#'), link.size());
    const std::string place = Decoded(std::string_view(link).substr(mark));
    if (mark == 0) return GoToTitle(app, place.substr(std::min<size_t>(1, place.size())));
    const fs::path file = FileOf(app, Decoded(std::string_view(link).substr(0, mark)));
    if (file.empty()) return app.Notify(LogLevel::Warning, "Preview", link + " is not opened from here");
    std::error_code problem;
    const std::string path = ShortPath(app, PathText(file));
    if (!IsMarkdown(path) || !fs::is_regular_file(file, problem)) return OpenLink(app, PathText(file) + (place.starts_with("#L") ? place : ""));
    // Who reads goes on reading.
    app.OpenDocument(std::string(kPreviewDocument) + path);
    if (PreviewEditor* other = dynamic_cast<PreviewEditor*>(app.ActiveEditor()); other && place.size() > 1) other->ShowTitle(place.substr(1));
}

// ─── The page ───────────────────────────────────────────────────────────────

float PreviewEditor::GuessHeight(const MarkBlock& block, float width) const {
    const float line = ReadingLine(m_look.text), room = std::max(width - Px(m_look.listIndent) * static_cast<float>(block.depth), 1.0f);
    switch (block.kind) {
    case MarkBlock::Kind::Code: return Px(m_look.between) + Px(16) + ReadingLine() * static_cast<float>(block.lines.size());
    case MarkBlock::Kind::Table: return Px(m_look.between) + (line + Px(8)) * static_cast<float>(block.rows.size());
    default: break;
    }
    size_t letters = 0;
    for (const MarkSpan& span : block.text) letters += span.text.size();
    return Px(m_look.between) + line * std::ceil(static_cast<float>(letters + 1) * TextPx(m_look.text) * 0.5f / room);
}

void PreviewEditor::PlaceRows(float width) {
    if (const float size = TextPx(m_look.text); width != m_width || size != m_size) {
        for (Shown& shown : m_shown) shown.isMeasured = false; // the old heights are the better guess
        m_width = width, m_size = size;
    }
    m_rows.clear();
    m_height = Px(kAbove);
    std::vector<bool> isHidden(m_shown.size(), false);
    for (size_t i = 0; i < m_shown.size(); ++i) {
        const MarkBlock& block = m_file.blocks[i];
        if (block.details) {
            const size_t around = i - static_cast<size_t>(block.details);
            isHidden[i] = isHidden[around] || !m_shown[around].state.isOpen;
        }
        if (isHidden[i]) continue;
        if (m_shown[i].height <= 0) m_shown[i].height = GuessHeight(block, width);
        m_rows.push_back({i, m_height});
        m_height += m_shown[i].height;
    }
}

void PreviewEditor::DrawRows(App& app, float left, float width, float place) {
    const float scroll = ImGui::GetScrollY(), view = ImGui::GetWindowHeight();
    const auto giveUp = std::chrono::steady_clock::now() + kMeasuring;
    bool hasTime = true;
    float y = Px(kAbove), moved = 0;
    std::string pressed;
    m_look.picture = [&](const std::string& address) { return PictureOf(app, address); };
    m_page.Begin();
    for (size_t r = 0; r < m_rows.size(); ++r) {
        const size_t i = m_rows[r].block;
        const MarkBlock& block = m_file.blocks[i];
        Shown& shown = m_shown[i];
        const bool isSeen = y + shown.height >= scroll && y <= scroll + view;
        // Code out of sight would make a window of ImGui for each block, and the guess of its height is good.
        const bool isMeasuring = !shown.isMeasured && block.kind != MarkBlock::Kind::Code && hasTime;
        if (isSeen || isMeasuring || m_page.IsCopying()) {
            ImGui::SetCursorPos({left, y});
            ImGui::PushID(static_cast<int>(i));
            m_page.StartPart(static_cast<uint32_t>(i));
            const bool wasOpen = shown.state.isOpen;
            const MarkBlock* before = r ? &m_file.blocks[m_rows[r - 1].block] : nullptr;
            if (before && before->kind == MarkBlock::Kind::Item && block.kind == MarkBlock::Kind::Item) m_page.Join("\n");
            if (std::string link = DrawMarkBlock(m_page, m_look, before, block, width, &shown.state); !link.empty()) pressed = std::move(link);
            ImGui::PopID();
            if (wasOpen != shown.state.isOpen) m_leads = true;
            if (block.kind == MarkBlock::Kind::Paragraph || block.kind == MarkBlock::Kind::Item) NameItem(PlainText(block.text));
            const float height = ImGui::GetCursorPosY() - y;
            if (y + shown.height <= place) moved += height - shown.height; // what grows above must not push what is being read
            shown.height = height, shown.isMeasured = true;
            if (isMeasuring && !isSeen) hasTime = std::chrono::steady_clock::now() < giveUp;
        }
        y += shown.height;
    }
    ImGui::SetCursorPos({left, y});
    ImGui::Dummy({width, Px(kBelow)});
    if (std::abs(place + moved - scroll) >= 1) ImGui::SetScrollY(place + moved);
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered())
        m_clickedLine = LineUnder(ImGui::GetMousePos().y - ImGui::GetWindowPos().y + scroll);
    m_page.End();
    m_look.picture = nullptr;
    if (!pressed.empty()) Open(app, pressed);
}

void PreviewEditor::HandleKeys() {
    if (!ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) || ImGui::GetIO().WantTextInput) return;
    const float page = ImGui::GetWindowHeight() * 0.9f, end = ImGui::GetScrollMaxY();
    const std::pair<ImGuiKey, float> steps[] = {{ImGuiKey_DownArrow, Px(kKeyStep)}, {ImGuiKey_UpArrow, -Px(kKeyStep)}, {ImGuiKey_PageDown, page}, {ImGuiKey_PageUp, -page}, {ImGuiKey_Home, -end}, {ImGuiKey_End, end}};
    for (const auto& [key, step] : steps)
        if (ImGui::IsKeyChordPressed(key, ImGuiInputFlags_Repeat)) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + step, 0.0f, end));
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A)) m_page.SelectAll();
}

void PreviewEditor::DrawPage(App& app, CodeEditor* code) {
    HandleKeys();
    if (!m_wantedTitle.empty() && !m_reading.IsWorking()) GoToTitle(app, std::exchange(m_wantedTitle, {}));
    const float room = ImGui::GetContentRegionAvail().x, width = ImFloor(std::clamp(room - 2 * Px(kMargin), 1.0f, Px(kMostWide))), left = ImFloor((room - width) / 2);
    PlaceRows(width);
    DrawRows(app, left, width, ScrollWith(code));
}

void PreviewEditor::Draw(App& app) {
    const auto start = std::chrono::steady_clock::now();
    const float work = WorkOfThread();
    DrawWhole(app);
    m_slowestWork = std::max(m_slowestWork, WorkOfThread() - work);
    m_slowest = std::max(m_slowest, std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count());
}

void PreviewEditor::DrawWhole(App& app) {
    const std::shared_ptr<Editor> editor = EditorOfFile(app, m_path);
    ReadText(app, editor);
    if (m_lastDrawn + 1 < ImGui::GetFrameCount() && m_wantedLine < 0 && m_wantedTitle.empty()) {
        m_leads = false;
        if (const CodeEditor* code = dynamic_cast<const CodeEditor*>(editor.get())) ScrollTo(code->FirstLine()); // it shows what the code shows
    }
    m_lastDrawn = ImGui::GetFrameCount();
    if (m_isMissing) return EmptyState(icon::kFileText, "This file is not there", m_path.c_str());
    if (std::exchange(m_wantsFocus, false)) ImGui::SetNextWindowFocus();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kBackground);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    ImGui::BeginChild("##preview", {0, 0}, 0, ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysVerticalScrollbar);
    DrawPage(app, dynamic_cast<CodeEditor*>(editor.get()));
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    // At the press, the group of the preview would take the keyboard back.
    if (m_clickedLine && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) app.OpenText(m_path, std::exchange(m_clickedLine, 0));
}

// ─── Checks ─────────────────────────────────────────────────────────────────

namespace {

size_t ColoursOf(const MarkBlock& code) {
    std::set<TokenKind> kinds;
    for (const std::vector<Token>& line : code.tokens)
        for (const Token& token : line)
            if (token.kind != TokenKind::Text) kinds.insert(token.kind);
    return kinds.size();
}

} // namespace

std::string PreviewEditor::State() const {
    constexpr const char* kKinds[] = {"text", "title", "item", "code", "table", "line", "details"};
    constexpr size_t kMost = 60;
    std::string blocks;
    for (size_t r = 0; r < std::min(m_rows.size(), kMost); ++r) {
        const MarkBlock& block = m_file.blocks[m_rows[r].block];
        std::string text = std::format("{} {}", m_file.lines[m_rows[r].block] + 1, kKinds[static_cast<int>(block.kind)]);
        if (block.level) text += std::to_string(block.level);
        if (block.kind == MarkBlock::Kind::Code) text += std::format(" {} {} in {} colours", block.language, block.lines.size(), ColoursOf(block));
        else if (block.kind == MarkBlock::Kind::Table) text += std::format(" {}x{}", block.rows.size(), block.sides.size());
        else text += " " + PlainText(block.text);
        blocks += (r ? "," : "") + Quoted(text);
    }
    size_t pictures = 0;
    for (const auto& [address, picture] : m_pictures) pictures += picture.isThere;
    return std::format("\"preview\":{},\"firstLine\":{:.1f},\"scroll\":{:.0f},\"height\":{:.0f},\"blocks\":[{}],\"count\":{},\"pictures\":{},\"link\":{},\"slowest\":{:.1f},\"slowestWork\":{:.1f},\"copied\":{}", Quoted(m_path), m_firstLine + 1, m_scroll, m_height, blocks,
                       m_file.blocks.size(), pictures, Quoted(m_pressed), m_slowest, m_slowestWork, Quoted(m_page.Copied()));
}

// ─── Commands ───────────────────────────────────────────────────────────────

bool IsMarkdown(const std::string& path) { return LanguageOf(path).grammar == Grammar::Markdown; }

bool HasPreview(const std::string& path) { return IsMarkdown(path) || IsSvg(path); }

bool CanPreview(const App& app) {
    const Document* front = app.ActiveDocument();
    return front && (front->IsPreview() || HasPreview(front->path));
}

void TogglePreview(App& app) {
    const Document& front = *app.ActiveDocument();
    if (front.IsPreview()) app.OpenDocument(front.Previewed());
    else app.OpenDocument(std::string(kPreviewDocument) + front.path);
}

void OpenPreviewBeside(App& app) {
    if (app.ActiveDocument()->IsPreview()) return TogglePreview(app);
    const std::string path = app.ActiveDocument()->path, name = std::string(kPreviewDocument) + path;
    const int home = app.activeGroup;
    const auto isIn = [&](const auto& which) { return std::ranges::find_if(app.documents, [&](const Document& document) { return document.group != home && which(document); }); };
    if (const auto open = isIn([&](const Document& document) { return document.Name() == name; }); open != app.documents.end()) {
        app.Activate(static_cast<size_t>(open - app.documents.begin()));
    } else {
        // Beside another preview, or in a new group, so that it does not cover a conversation.
        const auto other = isIn([](const Document& document) { return document.IsPreview(); });
        const int group = other == app.documents.end() ? app.NewGroup(Side::Right) : other->group;
        if (const auto here = std::ranges::find(app.documents, name, &Document::Name); here != app.documents.end()) app.MoveTab(static_cast<size_t>(here - app.documents.begin()), group);
        else app.OpenDocument(name, group);
    }
    app.OpenDocument(path); // the person goes on writing
}

} // namespace next
