#include "git/editor_diff.h"
#include "app/app.h"
#include "git/git.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr ImU32 kAddedBg = IM_COL32(70, 149, 74, 55);
constexpr ImU32 kRemovedBg = IM_COL32(200, 72, 66, 55);
constexpr ImU32 kFillerBg = IM_COL32(128, 128, 128, 20);
constexpr ImU32 kFillerHatch = IM_COL32(128, 128, 128, 45);
constexpr ImU32 kAddedText = IM_COL32(115, 201, 145, 255);
constexpr ImU32 kRemovedText = IM_COL32(241, 118, 118, 255);

/// Up to here a file is compared: the size that the code editor opens, and as many lines as the memory takes well.
constexpr size_t kMegabyte = size_t{1024} * 1024;
constexpr size_t kLargestText = 50 * kMegabyte;
constexpr std::ptrdiff_t kMostLines = 1'000'000;
/// Bytes of a line that are shown. All of it is compared.
constexpr size_t kLongestLine = 2000;
constexpr double kLookEvery = 1; // seconds
constexpr int kCommitsOfFile = 100;

bool IsMiddleOfLetter(char byte) { return (static_cast<unsigned char>(byte) & 0xC0) == 0x80; }

/// About how many letters of the mono font the text is wide. From U+1000 on a letter can take the place of two.
int ColumnsOf(std::string_view text) {
    constexpr int kTab = 4;
    int columns = 0;
    for (const char byte : text)
        if (!IsMiddleOfLetter(byte)) columns += byte == '\t' ? kTab : static_cast<unsigned char>(byte) > 0xE0 ? 2 : 1;
    return columns;
}

std::string TooLarge() { return std::format("This file is larger than the {} MB that are compared", kLargestText / kMegabyte); }

/// Why this text is not compared, empty when it can be.
std::string RefusalOf(std::string_view text) {
    if (text.size() > kLargestText) return TooLarge();
    if (!IsText(text)) return "This file is binary, so it has no lines to compare";
    if (std::ranges::count(text, '\n') > kMostLines) return std::format("This file has more than the {} lines that are compared", kMostLines);
    return "";
}

void DrawHatchedFiller(ImDrawList* draw, ImVec2 from, ImVec2 to) {
    draw->AddRectFilled(from, to, kFillerBg);
    draw->PushClipRect(from, to, true);
    const float step = Px(10);
    const float height = to.y - from.y;
    for (float x = from.x - height; x < to.x; x += step) {
        draw->AddLine({x, to.y}, {x + height, from.y}, kFillerHatch, 1.0f);
    }
    draw->PopClipRect();
}

float ButtonWidth(const char* image, const char* text) {
    const FieldRow field;
    return ImGui::CalcTextSize(Labeled(image, text).c_str()).x + 2 * ImGui::GetStyle().FramePadding.x;
}

} // namespace

DiffEditor::DiffEditor(App& app, std::string path, bool isStaged, std::string commitHash)
    : m_path(std::move(path)), m_isStaged(isStaged), m_commitHash(std::move(commitHash)) {
    Refresh(app);
}

// ─── The comparison, on another thread ──────────────────────────────────────

void DiffEditor::Fill(LoadedDiff& diff, const std::vector<DiffLine>& lines) {
    using Kind = DiffLine::Kind;
    diff.lines.reserve(lines.size());
    for (const DiffLine& line : lines) {
        std::string_view shown = line.text;
        const bool isCut = shown.size() > kLongestLine;
        if (isCut) {
            size_t end = kLongestLine;
            while (end > 0 && IsMiddleOfLetter(shown[end])) --end;
            shown = shown.substr(0, end);
        }
        const size_t start = diff.text.size();
        diff.text += shown;
        if (isCut) diff.text += "…";
        diff.lines.push_back({line.kind, line.before, line.after, start, diff.text.size() - start});
        diff.columns = std::max(diff.columns, ColumnsOf(shown) + (isCut ? 1 : 0));
        diff.lastNumber = std::max({diff.lastNumber, line.before, line.after});
    }
    diff.added = CountOf(lines, Kind::Added);
    diff.removed = CountOf(lines, Kind::Removed);

    // The lines that went and those that came in their place stand beside each other.
    const int count = static_cast<int>(lines.size());
    const auto kindOf = [&](int line) { return diff.lines[static_cast<size_t>(line)].kind; };
    for (int i = 0; i < count;) {
        if (kindOf(i) == Kind::Same) {
            diff.rows.push_back({i, i});
            ++i;
            continue;
        }
        std::vector<int> removed;
        std::vector<int> added;
        for (; i < count && kindOf(i) != Kind::Same; ++i) (kindOf(i) == Kind::Removed ? removed : added).push_back(i);
        for (size_t k = 0; k < std::max(removed.size(), added.size()); ++k) diff.rows.push_back({k < removed.size() ? removed[k] : -1, k < added.size() ? added[k] : -1});
    }
}

DiffEditor::LoadedDiff DiffEditor::Compare(const Source& source, bool isStaged, const std::string& commit) {
    LoadedDiff out;
    if (source.root.empty()) out.refusal = "This folder is in no git repository";
    else if (source.path.empty()) out.refusal = "This file is outside of the repository";
    if (!out.refusal.empty()) return out;

    const auto show = [&](const std::string& spec) { return Git::ShowFile(source.root, spec, kLargestText); };
    std::string from = source.from;
    std::optional<std::string> before;
    std::optional<std::string> after;
    if (!commit.empty()) {
        out.leftLabel = commit + "^", out.rightLabel = commit;
        before = show(commit + "^:" + source.path);
        after = show(commit + ":" + source.path);
        if (!before) {
            const std::vector<GitChange> files = Git::CommitFiles(source.root, commit);
            if (const auto found = std::ranges::find(files, source.path, &GitChange::path); found != files.end()) from = found->from;
            if (!from.empty()) before = show(commit + "^:" + from);
        }
    } else if (isStaged) {
        out.leftLabel = "HEAD", out.rightLabel = "Index (Staged)";
        before = show("HEAD:" + (from.empty() ? source.path : from));
        after = show(":" + source.path);
    } else {
        out.leftLabel = "Index / HEAD", out.rightLabel = "Working Tree";
        const std::string& name = from.empty() ? source.path : from;
        before = show(":" + name);
        if (!before) before = show("HEAD:" + name);
        std::error_code problem;
        if (std::filesystem::is_directory(source.file, problem)) out.refusal = "This is a folder, so it has no lines to compare";
        else if (const std::uintmax_t bytes = std::filesystem::file_size(source.file, problem); !problem) { // one that was deleted has no text
            if (bytes > kLargestText) out.refusal = TooLarge();
            else after = ReadFile(source.file);
        }
    }
    if (!from.empty()) out.leftLabel += "  " + from;
    if (out.refusal.empty() && !before && !after) out.refusal = "There is no text of this file to compare"; // a submodule, or one that left the index
    const std::string left = std::move(before).value_or("");
    const std::string right = std::move(after).value_or("");
    if (out.refusal.empty()) out.refusal = RefusalOf(left);
    if (out.refusal.empty()) out.refusal = RefusalOf(right);
    if (out.refusal.empty()) Fill(out, DiffOf(left, right));
    return out;
}

// ─── What it follows ────────────────────────────────────────────────────────

DiffEditor::Source DiffEditor::SourceOf(App& app) {
    const GitState& git = app.git.State();
    Source now;
    now.root = git.root;
    now.file = app.Resolve(m_path);
    now.path = app.git.RelativePath(now.file);
    if (!m_commitHash.empty()) return now; // the files of a commit never change
    now.head = git.commit;
    for (auto change = std::ranges::lower_bound(git.changes, now.path, {}, &GitChange::path); change != git.changes.end() && change->path == now.path; ++change) {
        if (change->isStaged != m_isStaged) continue;
        now.committed = change->committed, now.indexed = change->indexed;
        if (change->status == 'R' || change->status == 'C') now.from = change->from;
    }
    if (m_isStaged) return now;
    if (ImGui::GetTime() >= m_nextLook) {
        m_nextLook = ImGui::GetTime() + kLookEvery;
        std::error_code problem;
        m_written = std::filesystem::last_write_time(now.file, problem);
        m_bytes = std::filesystem::file_size(now.file, problem);
    }
    now.written = m_written, now.bytes = m_bytes;
    return now;
}

void DiffEditor::Refresh(App& app) {
    if (std::optional<LoadedDiff> done = m_loading.Take()) {
        m_loaded = std::move(*done);
        m_hasLoaded = true;
    }
    // One comparison at a time: what changes while a large one runs is seen after it, because the source is another one then.
    if (app.git.HasLooked() && !m_loading.IsWorking()) {
        if (Source now = SourceOf(app); now != m_source) {
            m_source = now;
            m_loading.Start([source = std::move(now), isStaged = m_isStaged, commit = m_commitHash] { return Compare(source, isStaged, commit); });
        }
    }
    if (m_loading.IsWorking() || !m_hasLoaded) app.host.Wake();
}

std::string DiffEditor::Status() const {
    const std::string mode = !m_commitHash.empty() ? "Commit " + m_commitHash : (m_isStaged ? "Staged Diff" : "Working Tree Diff");
    return std::format("{}    +{}  -{}    {}", mode, m_loaded.added, m_loaded.removed, m_isSideBySide ? "Side by Side" : "Inline");
}

std::string DiffEditor::State() const {
    return std::format("\"diffPath\":{},\"diffStaged\":{},\"diffSideBySide\":{},\"diffAdded\":{},\"diffRemoved\":{},\"diffLoaded\":{},\"diffRefusal\":{},\"diffLeft\":{},\"diffColumns\":{},\"diffScrollX\":{:.0f},\"diffCommits\":{}", Quoted(m_path), m_isStaged, m_isSideBySide,
                       m_loaded.added, m_loaded.removed, m_hasLoaded && !m_loading.IsWorking(), Quoted(m_loaded.refusal), Quoted(m_loaded.leftLabel), m_loaded.columns, m_scrollX, m_history ? static_cast<int>(m_history->commits.size()) : -1);
}

// ─── Drawing ────────────────────────────────────────────────────────────────

void DiffEditor::DrawHeader(App& app) {
    const float height = Px(32);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + width, from.y + height}, color::kSurface);
    draw->AddLine({from.x, from.y + height}, {from.x + width, from.y + height}, color::kEdge);

    struct HeaderButton {
        const char* image;
        const char* text;
    };
    const HeaderButton buttons[] = {{icon::kHistory, m_showHistory ? "Diff" : "History"}, {icon::kPanelLeft, m_isSideBySide ? "Inline" : "Side by Side"}, {icon::kFileCode, "Open File"}};
    const std::string added = std::format("+{}", m_loaded.added);
    const std::string removed = std::format("-{}", m_loaded.removed);
    PushText(nullptr, metric::kSmallText);
    const float countWidth = Px(12) + ImGui::CalcTextSize(added.c_str()).x + Px(6) + ImGui::CalcTextSize(removed.c_str()).x + Px(metric::kWideMargin);
    const float textY = from.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::PopFont();

    // The buttons take their place first, then the counts, and the path gets what is left. Without place for a path the buttons
    // go without their words.
    const float gap = Px(6);
    const float inside = width - Px(metric::kWideMargin) - Px(metric::kMargin);
    float buttonsWidth = 2 * gap;
    for (const HeaderButton& button : buttons) buttonsWidth += ButtonWidth(button.image, button.text);
    const bool isNarrow = inside - buttonsWidth - countWidth < Px(140);
    if (isNarrow) buttonsWidth = 2 * gap + 3 * Px(metric::kAction);

    PushText(GetFonts().bold, metric::kSmallText);
    ImGui::SetCursorScreenPos({from.x + Px(metric::kWideMargin), textY});
    ClippedText(m_path.c_str(), std::max(1.0f, inside - buttonsWidth - countWidth), color::kText);
    ImGui::PopFont();
    PushText(nullptr, metric::kSmallText);
    ImGui::SameLine(0, Px(12));
    Tinted(added.c_str(), kAddedText);
    ImGui::SameLine(0, Px(6));
    Tinted(removed.c_str(), kRemovedText);
    ImGui::PopFont();

    int pressed = -1;
    ImGui::SetCursorScreenPos({from.x + width - buttonsWidth - Px(metric::kMargin), from.y + (height - Px(isNarrow ? metric::kAction : metric::kField)) * 0.5f});
    for (int i = 0; const HeaderButton& button : buttons) {
        if (i) ImGui::SameLine(0, gap);
        if (isNarrow ? IconButton(button.text, button.image, button.text) : TextButton(button.image, button.text)) pressed = i;
        ++i;
    }
    if (pressed == 0) m_showHistory = !m_showHistory;
    else if (pressed == 1) m_isSideBySide = !m_isSideBySide, m_showHistory = false;
    else if (pressed == 2) app.OpenText(m_path);

    ImGui::SetCursorScreenPos({from.x, from.y + height});
}

void DiffEditor::DrawLabels() {
    const float width = ImGui::GetContentRegionAvail().x;
    const float half = std::floor((width - ImGui::GetStyle().ScrollbarSize - Px(1)) * 0.5f); // as the panes below
    const ImVec2 top = ImGui::GetCursorScreenPos();
    PushText(nullptr, metric::kTinyText);
    const float height = ImGui::GetTextLineHeight() + Px(6);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(top, {top.x + width, top.y + height}, color::kBackground);
    draw->AddLine({top.x + half, top.y}, {top.x + half, top.y + height}, color::kEdge);
    draw->AddLine({top.x, top.y + height}, {top.x + width, top.y + height}, color::kEdge);
    const float room = std::max(1.0f, half - 2 * Px(metric::kWideMargin));
    ImGui::SetCursorScreenPos({top.x + Px(metric::kWideMargin), top.y + Px(3)});
    ClippedText(m_loaded.leftLabel.c_str(), room, color::kMuted);
    ImGui::SetCursorScreenPos({top.x + half + Px(metric::kWideMargin), top.y + Px(3)});
    ClippedText(m_loaded.rightLabel.c_str(), room, color::kMuted);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos({top.x, top.y + height});
}

void DiffEditor::DrawLines() {
    if (m_isSideBySide) DrawLabels();
    const ImVec2 area = ImGui::GetContentRegionAvail();
    if (area.x < 1 || area.y < 1) return;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kBackground);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild(m_isSideBySide ? "##diff-sbs" : "##diff-inline", area, 0, ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_HorizontalScrollbar);
    PushText(GetFonts().mono, GetSettings().Number("code.text-size") / ImGui::GetStyle().FontScaleMain);
    const float letter = ImGui::CalcTextSize("0").x;
    const float lineHeight = std::floor(ImGui::GetTextLineHeight() + Px(4));
    const float textTop = std::floor((lineHeight - ImGui::GetFontSize()) * 0.5f);
    const float signX = Px(8) + static_cast<float>(std::max<size_t>(3, std::to_string(m_loaded.lastNumber).size())) * letter + Px(8);
    const float gutter = signX + letter + Px(8);
    const ImRect inside = ImGui::GetCurrentWindow()->InnerRect; // without the bars
    const float width = inside.GetWidth();
    const float half = std::floor((width - Px(1)) * 0.5f);
    m_scrollX = ImGui::GetScrollX();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    const auto drawCell = [&](int index, bool isLeft, float x, float cellWidth, float y) {
        const ImVec2 from(x, y);
        const ImVec2 to(x + cellWidth, y + lineHeight);
        if (index < 0) return DrawHatchedFiller(draw, from, to);
        const Line& line = m_loaded.lines[static_cast<size_t>(index)];
        const bool isAdded = line.kind == DiffLine::Kind::Added;
        const bool isChange = line.kind != DiffLine::Kind::Same;
        const ImU32 tint = !isChange ? color::kFaint : isAdded ? kAddedText : kRemovedText;
        if (isChange) draw->AddRectFilled(from, to, isAdded ? kAddedBg : kRemovedBg);
        const std::string number = std::to_string(isLeft ? line.before : line.after);
        draw->AddText({x + signX - Px(8) - static_cast<float>(number.size()) * letter, y + textTop}, tint, number.c_str());
        if (isChange) draw->AddText({x + signX, y + textTop}, tint, isAdded ? "+" : "-");
        const char* text = m_loaded.text.data() + line.start;
        draw->PushClipRect({x + gutter, y}, to, true);
        draw->AddText({x + gutter - m_scrollX, y + textTop}, color::kText, text, text + line.length);
        draw->PopClipRect();
    };

    // The rows are placed from the top of the window: among a million of them, a float from the top of the text misses by some pixels.
    const size_t count = m_isSideBySide ? m_loaded.rows.size() : m_loaded.lines.size();
    const double scrollY = ImGui::GetScrollY();
    for (auto i = static_cast<size_t>(scrollY / lineHeight); i < count; ++i) {
        const float y = inside.Min.y + static_cast<float>(static_cast<double>(i) * lineHeight - scrollY);
        if (y >= inside.Max.y) break;
        if (m_isSideBySide) {
            const SideRow row = m_loaded.rows[i];
            drawCell(row.left, true, inside.Min.x, half, y);
            draw->AddLine({inside.Min.x + half, y}, {inside.Min.x + half, y + lineHeight}, color::kEdge);
            drawCell(row.right, false, inside.Min.x + half + Px(1), width - half - Px(1), y);
        } else {
            drawCell(static_cast<int>(i), m_loaded.lines[i].kind == DiffLine::Kind::Removed, inside.Min.x, width, y);
        }
    }
    // Only the text moves to the side, so the bar goes as far as the longest line is wider than its pane.
    const float textWidth = gutter + static_cast<float>(m_loaded.columns) * letter + Px(metric::kWideMargin);
    ImGui::Dummy({width + std::max(0.0f, textWidth - (m_isSideBySide ? half : width)), static_cast<float>(count) * lineHeight});
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void DiffEditor::DrawFileHistory(App& app) {
    if (std::optional<FileHistory> read = m_readingHistory.Take()) m_history = std::move(*read);
    const GitState& git = app.git.State();
    // The commits know a file that is renamed in no commit yet only by its name before.
    const std::string path = !m_source ? "" : m_source->from.empty() ? m_source->path : m_source->from;
    if (!m_readingHistory.IsWorking() && app.git.HasLooked() && (!m_history || m_history->root != git.root || m_history->head != git.commit || m_history->path != path)) {
        m_readingHistory.Start([root = git.root, head = git.commit, path] { return FileHistory{root, head, path, path.empty() ? std::vector<GitCommit>() : Git::History(root, path, kCommitsOfFile)}; });
    }
    if (m_readingHistory.IsWorking()) app.host.Wake();
    if (!m_history) return EmptyState(icon::kHistory, "Loading history...", "");
    if (m_history->commits.empty()) return EmptyState(icon::kHistory, "No commit history", m_path.c_str());
    const ImVec2 area = ImGui::GetContentRegionAvail();
    if (area.x < 1 || area.y < 1) return;
    ImGui::BeginChild("##diff-history", area);
    float hashWidth = 0;
    for (const GitCommit& commit : m_history->commits) hashWidth = std::max(hashWidth, ImGui::CalcTextSize(commit.hash.c_str()).x);
    for (const GitCommit& commit : m_history->commits) {
        const float width = ImGui::GetContentRegionAvail().x;
        const float height = std::max(Px(metric::kRow), ImGui::GetTextLineHeight());
        const ImVec2 from = ImGui::GetCursorScreenPos();
        ImGui::Dummy({width, height});
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f;
        const std::string meta = std::format("{} · {}", commit.author, commit.when);
        const float textX = from.x + Px(metric::kWideMargin) + hashWidth + Px(metric::kWideMargin);
        const float metaX = std::max(textX, from.x + width - ImGui::CalcTextSize(meta.c_str()).x - Px(metric::kWideMargin));
        draw->AddText({from.x + Px(metric::kWideMargin), y}, color::kFaint, commit.hash.c_str());
        draw->PushClipRect({textX, from.y}, {std::max(textX, metaX - Px(metric::kWideMargin)), from.y + height}, true);
        draw->AddText({textX, y}, color::kText, commit.subject.c_str());
        draw->PopClipRect();
        draw->AddText({metaX, y}, color::kMuted, meta.c_str());
    }
    if (m_history->commits.size() == static_cast<size_t>(kCommitsOfFile)) Muted(std::format("Only the last {} commits are shown", kCommitsOfFile).c_str());
    ImGui::EndChild();
}

void DiffEditor::Draw(App& app) {
    Refresh(app); // not in BeginFrame, which only the active document gets: a diff beside the file that is edited follows it too
    ImGui::PushID(m_path.c_str());
    DrawHeader(app);
    if (m_showHistory) DrawFileHistory(app);
    else if (!m_hasLoaded) EmptyState(icon::kGitBranch, "Loading diff...", "");
    else if (!m_loaded.refusal.empty()) EmptyState(icon::kFileText, m_loaded.refusal.c_str(), m_path.c_str());
    else if (m_loaded.added == 0 && m_loaded.removed == 0) EmptyState(icon::kCheck, "No differences", m_path.c_str());
    else DrawLines();
    ImGui::PopID();
}

} // namespace next
