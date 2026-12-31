#include "code/editor_code.h"
#include "agent/diff.h"
#include "app/app.h"
#include "code/script_run.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "settings/workspace_file.h"
#include "terminal/terminal.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

constexpr uintmax_t kMegabyte = 1024 * 1024;
constexpr uintmax_t kLargestFile = 50 * kMegabyte;
constexpr std::string_view kMark = "\xEF\xBB\xBF";
constexpr float kGoToWidth = 420;
constexpr double kLongestPause = 1; // seconds

/// Reads the program from the input and prints "line<tab>message" when its grammar is wrong.
constexpr const char* kPythonCheck = "import sys\n"
                                     "try: compile(sys.stdin.read(), 'file', 'exec')\n"
                                     "except SyntaxError as error: print(error.lineno, error.msg, sep='\\t')\n";

uint64_t NextNumber() {
    static uint64_t last = 0;
    return ++last;
}

bool IsPython(const Language& language) { return std::string_view(language.name) == "Python"; }

long long Letters(std::string_view text) {
    return std::ranges::count_if(text, [](char letter) { return (static_cast<unsigned char>(letter) & 0xC0) != 0x80; });
}

/// Which lines of the text are not as in the last commit. A line that took the place of another one is a change, not a new one.
/// The commit has the tabs and the mark of the file, and the text on the screen has neither.
CodeDiffMarks MarksOf(std::string_view head, std::string_view text, int tab) {
    using Kind = DiffLine::Kind;
    if (head.starts_with(kMark)) head.remove_prefix(kMark.size());
    const std::vector<DiffLine> diff = DiffOf(AsShown(head, tab), text);
    CodeDiffMarks marks;
    for (size_t i = 0; i < diff.size();) {
        if (diff[i].kind == Kind::Same) {
            marks.lines.push_back(LineChange::None), ++i;
            continue;
        }
        size_t removed = 0, added = 0;
        for (; i < diff.size() && diff[i].kind != Kind::Same; ++i) ++(diff[i].kind == Kind::Removed ? removed : added);
        marks.lines.insert(marks.lines.end(), std::min(removed, added), LineChange::Modified);
        if (added > removed) marks.lines.insert(marks.lines.end(), added - removed, LineChange::Added);
        else if (removed > added) marks.deletedAfter.push_back(static_cast<int>(marks.lines.size()) - 1);
    }
    return marks;
}

} // namespace

CodeEditor::CodeEditor(App& app, std::string path) : m_path(std::move(path)), m_number(NextNumber()), m_language(LanguageOf(m_path)), m_view(m_buffer, m_language) { Load(app.Resolve(m_path)); }

// ─── The file ───────────────────────────────────────────────────────────────

std::string_view CodeEditor::TextOfDisk() const { return std::string_view(m_disk.Text()).substr(m_hasMark ? kMark.size() : 0); }

void CodeEditor::Load(const std::filesystem::path& file) {
    if (IsUntitled(m_path)) return void(m_tab = IndentSize());
    std::error_code missing;
    const uintmax_t size = std::filesystem::file_size(file, missing);
    if (!missing && size > kLargestFile) {
        m_refusal = "This file is too large to open";
        m_refusalDetail = std::format("It has {} MB. Files of up to {} MB can be edited", size / kMegabyte, kLargestFile / kMegabyte);
        return;
    }
    m_disk.Open(file);
    if (!IsText(m_disk.Text())) {
        m_refusal = "This file is not shown as text";
        m_refusalDetail = "It is binary, or in an encoding that is not supported";
        return;
    }
    m_hasMark = m_disk.Text().starts_with(kMark);
    m_hasReturns = m_disk.Text().contains("\r\n");
    m_hasTabs = m_disk.Text().starts_with('\t') || m_disk.Text().contains("\n\t");
    m_tab = IndentSize();
    m_buffer = TextBuffer(TextOfDisk());
    ReadTabs();
}

void CodeEditor::ReadTabs() {
    m_view.SetTabs(nullptr);
    m_readingTabs.Drop();
    if (TextOfDisk().contains('\t')) m_readingTabs.Start([text = std::string(TextOfDisk()), tab = m_tab] { return std::make_shared<const TabbedLines>(text, tab); });
}

std::string CodeEditor::TextForDisk() const { return m_disk.TextFor((m_hasMark ? std::string(kMark) : "") + WithTabsOf(m_buffer.Text(), std::string(TextOfDisk()), m_tab)); }

void CodeEditor::Save(App& app) {
    if (IsUntitled(m_path)) return app.SaveAs(m_path);
    if (!CanSave()) return app.Notify(LogLevel::Warning, "Code", File() + " was not saved: it is not open as text");
    if (const std::string problem = m_disk.Write(TextForDisk()); !problem.empty()) return app.Notify(LogLevel::Warning, "Code", File() + " was not saved: " + problem);
    m_buffer.MarkSaved();
    ReadTabs();
    app.Log(LogLevel::Info, "Code", File() + " saved");
    app.FileSaved(m_path);
}

std::string CodeEditor::Rewrite(App& app, std::string text, std::string label) {
    if (std::string problem = m_disk.Write(std::move(text)); !problem.empty()) return problem;
    m_buffer.ReplaceAll(AsShown(TextOfDisk(), m_tab), std::move(label));
    m_buffer.MarkSaved();
    ReadTabs();
    app.FileSaved(m_path);
    return "";
}

void CodeEditor::FollowFile(App& app) {
    if (!CanSave() || !m_disk.HasChanged(ImGui::GetTime())) return;
    if (IsDirty()) return app.Notify(LogLevel::Warning, "Code", File() + " was changed by another program. Yours stays on the screen, and saving asks before it replaces that version");
    const TextBuffer before = m_buffer;
    Load(app.Resolve(m_path));
    if (!CanSave()) return void(m_buffer = TextBuffer(""));
    const std::string text = m_buffer.Text();
    m_buffer = before; // it keeps the undo and the place of the cursor
    m_buffer.ReplaceAll(text, "Change by another program");
    m_buffer.MarkSaved();
    app.Log(LogLevel::Info, "Code", File() + " was changed by another program and was read again");
}

CodeState CodeEditor::Keep(bool withText) const {
    CodeState state{m_buffer.cursor, m_buffer.anchor, m_view.FirstLine(), {}, {}};
    if (withText && IsDirty()) state.unsaved = m_buffer.Text(), state.version = m_disk.Version();
    return state;
}

void CodeEditor::Restore(const CodeState& state) {
    if (!CanSave()) return;
    if (state.unsaved && *state.unsaved != m_buffer.Text()) m_buffer.ReplaceAll(*state.unsaved, "Changes that were not saved");
    if (state.unsaved && state.version != m_disk.Version()) m_disk.ComesFromOlder();
    m_buffer.MoveTo(state.anchor, false);
    m_buffer.MoveTo(state.cursor, true);
    m_view.ScrollTo(std::clamp(state.scroll, 0.0f, static_cast<float>(m_buffer.Lines().size())));
}

// ─── Checks ─────────────────────────────────────────────────────────────────

void CodeEditor::BeginFrame(App& app, float seconds) {
    if (ImGui::GetFrameCount() > m_lastFrame + 1) m_view.Focus(); // the document has just come to the front
    m_lastFrame = ImGui::GetFrameCount();
    FollowFile(app);
    if (m_seenRevision != m_buffer.Revision()) m_quietSeconds = 0;
    if (std::vector<Caret> carets = m_buffer.Carets(); m_seenRevision != m_buffer.Revision() || carets != m_seenCarets) {
        m_selected = 0;
        for (const Caret& caret : carets) m_selected += Letters(m_buffer.TextBetween(caret.Start(), caret.End()));
        m_seenCarets = std::move(carets);
    }
    m_seenRevision = m_buffer.Revision();
    m_quietSeconds += seconds;
    if (m_checkedRevision != m_buffer.Revision() && (m_checkedRevision < 0 || (GetSettings().On("code.check") && m_quietSeconds > GetSettings().Number("code.check-delay") / 1000))) Check();
    ReadPythonCheck();
    std::vector<CodeProblem> found = m_checked;
    for (const Plugin& plugin : app.plugins.all)
        if (plugin.errorPath == m_path && plugin.state == PluginState::Failed && plugin.errorLine > 0 && m_checked.empty()) found.push_back({plugin.errorLine, plugin.error, "Plugin"});
    for (const Mod& mod : app.mods.all)
        if (mod.errorPath == m_path && mod.errorLine > 0 && m_checked.empty()) found.push_back({mod.errorLine, mod.error, "Mod"});
    if (found == m_found) return;
    m_found = std::move(found);
    JoinProblems();
}

void CodeEditor::JoinProblems() {
    m_problems = m_served;
    for (const CodeProblem& each : m_found) // the server says the same with the exact letters
        if (std::ranges::none_of(m_served, [&](const CodeProblem& other) { return other.line == each.line && other.level == ProblemLevel::Error; })) m_problems.push_back(each);
    std::ranges::stable_sort(m_problems, {}, &CodeProblem::line);
}

void CodeEditor::SetServerProblems(std::vector<CodeProblem> problems) {
    if (problems == m_served) return;
    m_served = std::move(problems);
    JoinProblems();
}

void CodeEditor::MoveServerProblems(int lines) {
    if (m_served.empty()) return;
    const int cursor = m_buffer.cursor.line, first = cursor - std::max(lines, 0); // the line that the change began in
    for (CodeProblem& each : m_served) {
        if (each.from.line <= first) continue;
        const int moved = std::max(each.from.line + lines, first) - each.from.line;
        each.line += moved, each.from.line += moved, each.to.line += moved;
    }
    JoinProblems();
}

void CodeEditor::Check() {
    m_checkedRevision = m_buffer.Revision();
    if (!IsPython(m_language)) return;
    static const std::filesystem::path python = FindPython();
    if (python.empty() || !m_python.Start(python, {"-X", "utf8", "-c", kPythonCheck})) return;
    m_python.SendAllAndClose(m_buffer.Text());
    m_pythonAnswer.clear();
}

void CodeEditor::ReadPythonCheck() {
    if (!m_python.Id()) return;
    const bool isRunning = m_python.IsRunning();
    for (const std::string& line : m_python.ReadLines()) m_pythonAnswer = line;
    if (isRunning) return;
    m_python.Kill();
    m_checked.clear();
    const size_t tab = m_pythonAnswer.find('\t');
    if (tab != std::string::npos) m_checked.push_back({std::atoi(m_pythonAnswer.c_str()), m_pythonAnswer.substr(tab + 1), "Python"});
}

const std::vector<Symbol>& CodeEditor::Symbols() const {
    if (std::exchange(m_symbolsRevision, m_buffer.Revision()) != m_buffer.Revision()) m_symbols = FindSymbols(m_language, m_buffer.Lines());
    return m_symbols;
}

std::string CodeEditor::Status() const {
    if (!CanSave()) return "";
    const std::string file = std::format("{}: {}    UTF-8{}    {}    {}", m_hasTabs ? "Tab Size" : "Spaces", IndentSize(), m_hasMark ? " with BOM" : "", m_hasReturns ? "CRLF" : "LF", m_language.name);
    if (const size_t others = m_buffer.Others().size(); others > 0) return std::format("{} selections{}    {}", others + 1, m_selected ? std::format(" ({} characters selected)", m_selected) : "", file);
    const Position cursor = m_buffer.cursor;
    const long long column = Letters(std::string_view(m_buffer.Lines()[static_cast<size_t>(cursor.line)]).substr(0, static_cast<size_t>(cursor.column))) + 1;
    const std::string selected = m_buffer.HasSelection() ? std::format(" ({} selected)", m_selected) : "";
    return std::format("Ln {}, Col {}{}    {}", cursor.line + 1, column, selected, file);
}

std::string CodeEditor::State() const {
    const Position cursor = m_buffer.cursor;
    const std::string marks = m_comparing.IsWorking() || (m_headText && m_diffRevision != m_buffer.Revision()) ? "\"comparing\"" : !m_headText ? "null" : std::format("[{},{},{}]", std::ranges::count(m_diffMarks.lines, LineChange::Added), std::ranges::count(m_diffMarks.lines, LineChange::Modified), m_diffMarks.deletedAfter.size());
    return std::format("\"line\":{},\"column\":{},\"cursors\":{},\"lines\":{},\"textTop\":[{:.0f},{:.1f}],\"lineText\":{},\"problems\":{},\"firstProblem\":{},\"hiddenLines\":{},\"row\":{},\"rows\":{},\"suggestions\":{},\"symbols\":{},\"refusal\":{},\"marks\":{},{},{}", cursor.line + 1, cursor.column + 1,
                       m_buffer.Others().size() + 1, m_buffer.Lines().size(), m_view.TextStart(), m_view.FirstLine(), Quoted(m_buffer.Lines()[static_cast<size_t>(cursor.line)]), m_problems.size(), Quoted(m_problems.empty() ? "" : m_problems.front().text),
                       m_view.HiddenLines(), m_view.CursorRow() + 1, m_view.Rows(), m_view.Suggestions(), Symbols().size(), Quoted(m_refusal), marks, m_view.HelpState(), ScriptState());
}

// ─── Drawing ────────────────────────────────────────────────────────────────

void CodeEditor::Run(App& app) {
    if (IsDirty()) Save(app);
    if (!IsDirty()) RunInTerminal(app, m_path);
}

/// The keys of this document, unless the person is typing in another part of the window.
void CodeEditor::TakeShortcuts(App& app) {
    const bool isTypingElsewhere = !ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && (ImGui::GetActiveID() || TerminalHasKeys());
    if (isTypingElsewhere) return;
    const auto pressed = [](int key) { return ImGui::Shortcut(ImGuiMod_Ctrl | key, ImGuiInputFlags_RouteGlobal); };
    if (pressed(ImGuiKey_F)) m_view.OpenFind(false);
    if (pressed(ImGuiKey_H)) m_view.OpenFind(true);
    if (pressed(ImGuiKey_G)) m_openGoTo = true;
    if (IsPython(m_language) && pressed(ImGuiKey_Enter)) Run(app);
}

/// Asks for a line, or a line and a column as "12:5", at the top of the document.
void CodeEditor::DrawGoToLine(ImVec2 top) {
    if (std::exchange(m_openGoTo, false)) ImGui::OpenPopup("##goto"), m_goTo.clear();
    ImGui::SetNextWindowPos(top, ImGuiCond_Always, {0.5f, 0});
    if (!ImGui::BeginPopup("##goto")) return;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    {
        const FieldRow row;
        ImGui::SetNextItemWidth(Px(kGoToWidth));
        const bool isDone = ImGui::InputTextWithHint("##line", "Go to line", &m_goTo, ImGuiInputTextFlags_EnterReturnsTrue);
        if (const int line = std::atoi(m_goTo.c_str()); isDone && line > 0) {
            GoToLine(line);
            const size_t colon = m_goTo.find(':');
            const std::string_view text = m_buffer.Lines()[static_cast<size_t>(m_buffer.cursor.line)];
            size_t column = 0;
            for (int left = colon == std::string::npos ? 1 : std::atoi(m_goTo.c_str() + colon + 1); left > 1 && column < text.size(); --left)
                do ++column;
                while (column < text.size() && (static_cast<unsigned char>(text[column]) & 0xC0) == 0x80);
            m_buffer.MoveTo({m_buffer.cursor.line, static_cast<int>(column)}, false);
        }
        if (isDone) {
            ImGui::CloseCurrentPopup();
            for (const ImGuiKey key : {ImGuiKey_Enter, ImGuiKey_KeypadEnter}) ImGui::SetKeyOwner(key, ImGui::GetID("##goto"), ImGuiInputFlags_LockThisFrame); // the text has the keyboard again in this frame
        }
    }
    Muted(std::format("Current line: {}. Type a line number between 1 and {} to navigate to.", m_buffer.cursor.line + 1, m_buffer.Lines().size()).c_str());
    ImGui::EndPopup();
}

void CodeEditor::RefreshDiffMarks(App& app) {
    if (!CanSave()) return;
    const GitState& git = app.git.State();
    if (m_headCommit != git.commit || m_headRoot != git.root) {
        m_headCommit = git.commit, m_headRoot = git.root;
        m_headReading.Drop();
        const std::string path = git.commit.empty() || IsUntitled(m_path) ? "" : app.git.RelativePath(app.Resolve(m_path));
        if (path.empty()) m_headText.reset(), m_comparing.Drop(), m_diffMarks = {};
        else m_headReading.Start([root = git.root, spec = "HEAD:" + path] { return Git::ShowFile(root, spec); });
    }
    if (std::optional<std::optional<std::string>> read = m_headReading.Take()) {
        m_headText = *read ? std::make_shared<const std::string>(std::move(**read)) : nullptr;
        m_comparing.Drop();
        m_diffRevision = -1;
        if (!m_headText) m_diffMarks = {}; // the old ones stay until the new ones are there, so that a commit does not make them blink
    }
    const double now = ImGui::GetTime();
    if (std::optional<CodeDiffMarks> marks = m_comparing.Take()) m_diffMarks = std::move(*marks), m_comparisonTook = now - m_comparisonStart;
    if (std::exchange(m_typedRevision, m_buffer.Revision()) != m_buffer.Revision()) m_typedAt = now;
    // One comparison at a time, and only when the person rests as long as the one before took: each takes a copy of the text in the
    // thread of the window, which is felt in a file of many MB. A small file is compared at each letter.
    const bool isOld = m_headText && m_diffRevision != m_buffer.Revision();
    if (isOld && !m_comparing.IsWorking() && now - m_typedAt >= std::min(m_comparisonTook, kLongestPause)) {
        m_diffRevision = m_buffer.Revision();
        m_comparisonStart = now;
        m_comparing.Start([head = m_headText, text = m_buffer.Text(), tab = m_tab] { return MarksOf(*head, text, tab); });
    }
    if (m_headReading.IsWorking() || m_comparing.IsWorking() || isOld) app.host.Wake();
}

void CodeEditor::Draw(App& app) {
    if (!CanSave()) return EmptyState(icon::kFileText, m_refusal.c_str(), m_refusalDetail.c_str());
    RefreshDiffMarks(app); // not in BeginFrame, which only the active document gets: a file beside it follows a commit too
    ImGui::PushID(m_path.c_str());
    TakeShortcuts(app);
    if (IsWorkspaceFile(PathFrom(m_path))) { // it came as a text, and is more often for its project
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(metric::kMargin));
        if (TextButton(icon::kFolderOpen, "Open Project", true)) app.OpenWorkspace(app.Resolve(m_path));
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        Muted("This file opens a project in the place of this one");
    }
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    DrawGoToLine({corner.x + ImGui::GetContentRegionAvail().x * 0.5f, corner.y + Px(metric::kGap)});
    if (m_view.Draw(m_problems, IsPython(m_language) ? "Run Python File  (Ctrl+Enter)" : nullptr, m_headText != nullptr ? &m_diffMarks : nullptr)) Run(app);
    if (std::optional<std::shared_ptr<const TabbedLines>> tabs = m_readingTabs.Take()) m_view.SetTabs(std::move(*tabs));
    if (m_view.IsSearching() || m_readingTabs.IsWorking()) app.host.Wake();
    ImGui::PopID();
}

} // namespace next
