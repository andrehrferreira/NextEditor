#include "app/app.h"
#include "app/panels.h"
#include "code/editor_code.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/file_icons.h"
#include "ui/file_list.h"
#include "ui/find_text.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/replace_work.h"
#include "ui/widgets.h"
#include <algorithm>
#include <atomic>
#include <format>
#include <imgui_stdlib.h>

namespace next {
namespace {

/// Seconds without typing before the search begins.
constexpr double kQuiet = 0.25;
/// Files that are looked at again one by one. With more of them the whole search begins again.
constexpr size_t kFewFiles = 50;
constexpr ImU32 kFoundBack = IM_COL32(234, 92, 0, 85);
constexpr ImU32 kOldBack = IM_COL32(231, 148, 142, 60);
constexpr ImU32 kNewBack = IM_COL32(134, 200, 142, 60);

struct SearchState {
    TextQuery query;
    TextQuery searched;
    SearchResults results;
    /// Of the results, and what finds them again. Empty when there is nothing to find.
    TextQuery found;
    std::optional<TextFinder> finder;
    Later<SearchResults> searching;
    double quietSince = 0;
    int version = -1;
    std::set<std::string> closed;
    /// Versions of the texts that are not saved, as the results have them.
    std::map<std::string, int> unsaved;
    double unsavedSince = 0;
    /// The field for the new text is open, and the results show what they would become.
    bool replaces = false;
    std::string with;
};

/// Counts the searches, so that one that is old stops by itself.
std::atomic<int> g_newest = 0;

const CodeEditor* UnsavedCode(const App& app, const std::string& path) {
    const auto tab = std::ranges::find(app.documents, path, &Document::path);
    return tab != app.documents.end() && app.IsDirty(*tab) ? dynamic_cast<const CodeEditor*>(tab->editor.get()) : nullptr;
}

/// The files whose text is not as on the disk, with the version of it. A tab that was not shown yet since the editor opened can
/// have such a text too, and then gets its editor now.
std::map<std::string, int> UnsavedFiles(App& app) {
    std::map<std::string, int> files;
    for (size_t i = 0; i < app.documents.size(); ++i) {
        if (app.documents[i].path.empty()) continue;
        if (!app.documents[i].editor && app.documents[i].kept.contains("\"unsaved\"")) app.EditorOf(i);
        if (const CodeEditor* code = UnsavedCode(app, app.documents[i].path)) files[code->Path()] = code->Buffer().Revision();
    }
    return files;
}

/// Looks again in one file.
void SearchAgain(const App& app, SearchState& state, const std::vector<std::string>& files, const std::string& path) {
    if (!state.finder || !std::ranges::contains(files, path)) return;
    std::vector<FileMatches>& listed = state.results.files;
    const auto place = std::ranges::lower_bound(listed, path, {}, &FileMatches::path);
    const bool isListed = place != listed.end() && place->path == path;
    if (isListed) state.results.count -= place->matches.size();
    const CodeEditor* const code = UnsavedCode(app, path);
    std::vector<TextMatch> matches;
    try {
        matches = MatchesOf(*state.finder, code ? code->Buffer().Text() : SearchedText(app.folder / PathFrom(path)), kMostMatches - state.results.count);
    } catch (const std::regex_error&) {
        matches.clear(); // the next whole search says so
    }
    state.results.count += matches.size();
    if (isListed && matches.empty()) listed.erase(place);
    else if (isListed) place->matches = std::move(matches);
    else if (!matches.empty()) listed.insert(place, {path, std::move(matches)});
}

/// Keeps the results in step with what is typed in the tabs and what was replaced, without a search in all the files.
void FollowTexts(App& app, SearchState& state, const std::vector<std::string>& files) {
    std::vector<std::string> changed = GetReplaceWork().TakeChanged();
    if (!changed.empty() && (state.searching.IsWorking() || changed.size() > kFewFiles)) state.version = -1;
    std::map<std::string, int> unsaved = UnsavedFiles(app);
    if (unsaved == state.unsaved) state.unsavedSince = ImGui::GetTime();
    else if (ImGui::GetTime() - state.unsavedSince < kQuiet) app.host.Wake();
    else {
        for (const auto& [path, version] : unsaved)
            if (const auto before = state.unsaved.find(path); before == state.unsaved.end() || before->second != version) changed.push_back(path);
        for (const auto& [path, version] : state.unsaved)
            if (!unsaved.contains(path)) changed.push_back(path);
        state.unsaved = std::move(unsaved);
    }
    if (changed.size() <= kFewFiles)
        for (const std::string& path : changed) SearchAgain(app, state, files, path);
}

void Follow(App& app, SearchState& state, const std::vector<std::string>& files) {
    if (std::optional<SearchResults> found = state.searching.Take()) {
        state.results = std::move(*found), state.found = state.searched;
        state.finder.reset();
        if (state.results.problem.empty()) state.finder.emplace(state.found);
    }
    FollowTexts(app, state, files);
    const bool isOther = state.query != state.searched, isStale = state.version != GetFileList().Version() && !state.query.text.empty();
    if ((!isOther && !isStale) || ImGui::GetTime() - state.quietSince < kQuiet || !GetFileList().Version()) return;
    if (isOther) state.closed.clear();
    state.searched = state.query;
    state.version = GetFileList().Version();
    const int number = ++g_newest;
    state.searching.Drop();
    if (state.query.text.empty()) return state.results = {}, state.finder.reset();
    std::map<std::string, std::string> unsaved;
    state.unsaved = UnsavedFiles(app);
    for (const auto& [path, version] : state.unsaved) unsaved[path] = UnsavedCode(app, path)->Buffer().Text();
    state.searching.Start([folder = app.folder, files, unsaved = std::move(unsaved), query = state.query, number] { return SearchFiles(folder, files, unsaved, query, g_newest, number); });
}

/// The results are of what is in the field, and nothing is being replaced.
bool CanReplace(const SearchState& state) { return state.replaces && state.finder && state.results.count && state.query == state.found && !GetReplaceWork().IsBusy(); }

ReplaceWork::Job JobOf(const SearchState& state, std::vector<FileMatches> files) { return {state.found, state.with, std::move(files), false}; }

bool Toggle(const char* id, const char* image, const char* tooltip, bool& value) {
    const bool pressed = IconButton(id, image, tooltip, value);
    if (pressed) value = !value;
    return pressed;
}

/// One line of the list: a file, or a match in the file before it.
struct Line {
    const FileMatches* file;
    const TextMatch* match;
};

/// The button at the right end of a row, drawn over it.
bool RowButton(ImVec2 corner, const char* name, const char* image) {
    const ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({corner.x - Px(metric::kAction), corner.y + Px(metric::kRow - metric::kAction) * 0.5f});
    const bool isPressed = IconButton("replace", image, name);
    ImGui::SetCursorScreenPos(after);
    ImGui::Dummy({0, 0});
    return isPressed;
}

/// Draws a part of a line on its color, and returns where it ends.
float Marked(ImVec2 at, const std::string& text, ImU32 back) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float end = at.x + ImGui::CalcTextSize(text.c_str()).x;
    draw->AddRectFilled({at.x, at.y - 1}, {end, at.y + ImGui::GetFontSize() + 1}, back);
    draw->AddText(at, color::kText, text.c_str());
    return end;
}

void DrawLine(App& app, SearchState& state, const Line& line) {
    const float height = Px(metric::kRow);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float right = from.x + ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemAllowOverlap();
    const bool isPressed = ImGui::Selectable("##line", false, 0, {0, height});
    const bool hasButton = CanReplace(state) && ImGui::IsMouseHoveringRect(from, {right, from.y + height}) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f;
    if (!line.match) {
        const FileMatches& file = *line.file;
        const bool isOpen = !state.closed.contains(file.path);
        const std::string name = file.path.substr(file.path.rfind('/') + 1), count = std::to_string(file.matches.size());
        const FileIcon image = IconOf(name);
        draw->AddText({from.x, y}, color::kMuted, isOpen ? icon::kChevronDown : icon::kChevronRight);
        draw->AddText({from.x + Px(metric::kTwistie), y}, image.tint, image.image);
        const float x = from.x + 2 * Px(metric::kTwistie), end = right - ImGui::CalcTextSize(count.c_str()).x - Px(metric::kMargin);
        draw->AddText({x, y}, color::kText, name.c_str());
        draw->PushClipRect(from, {end - Px(metric::kMargin), from.y + height}, true);
        if (file.path.size() > name.size()) draw->AddText({x + ImGui::CalcTextSize(name.c_str()).x + Px(metric::kMargin), y}, color::kFaint, file.path.substr(0, file.path.size() - name.size() - 1).c_str());
        draw->PopClipRect();
        Tooltip(file.path.c_str());
        if (!hasButton) draw->AddText({end, y}, color::kMuted, count.c_str());
        else if (RowButton({right, from.y}, "Replace All in File", icon::kRepeat)) return GetReplaceWork().Start(JobOf(state, {file}));
        if (isPressed && !state.closed.erase(file.path)) state.closed.insert(file.path);
        return;
    }
    const TextMatch& match = *line.match;
    const float x = from.x + 2 * Px(metric::kTwistie);
    const std::string before = match.text.substr(0, match.from), found = match.text.substr(match.from, match.size), after = match.text.substr(std::min(match.text.size(), match.from + match.size));
    const std::string becomes = CanReplace(state) ? state.finder->NewText(*match.whole, match.at, match.size, state.with) : "";
    NameItem(CanReplace(state) ? std::format("{}[{} > {}]{}", before, found, becomes, after) : match.text);
    draw->PushClipRect(from, {hasButton ? right - Px(metric::kAction) : right, from.y + height}, true);
    draw->AddText({x, y}, color::kMuted, before.c_str());
    const float start = x + ImGui::CalcTextSize(before.c_str()).x;
    float end = Marked({start, y}, found, CanReplace(state) ? kOldBack : kFoundBack);
    if (CanReplace(state)) {
        const float middle = std::round(y + ImGui::GetFontSize() * 0.55f);
        draw->AddLine({start, middle}, {end, middle}, color::kRed, std::max(1.0f, Px(1)));
        end = Marked({end, y}, becomes, kNewBack);
    }
    draw->AddText({end, y}, color::kMuted, after.c_str());
    draw->PopClipRect();
    if (hasButton && RowButton({right, from.y}, "Replace", icon::kCornerDownRight)) return GetReplaceWork().Start(JobOf(state, {{line.file->path, {match}}}));
    if (isPressed) app.OpenText(line.file->path, match.line);
}

/// The new text, under the one that is looked for, and the button for all that is listed.
void DrawReplace(SearchState& state, float width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(metric::kAction) + ImGui::GetStyle().ItemSpacing.x);
    ImGui::SetNextItemWidth(width);
    {
        const FieldRow row;
        ImGui::InputTextWithHint("##replace", "Replace", &state.with, ImGuiInputTextFlags_EscapeClearsAll);
    }
    ImGui::SameLine();
    if (!IconButton("replace-all", icon::kRepeat, "Replace All", false, CanReplace(state))) return;
    ReplaceWork::Job job = JobOf(state, state.results.files);
    job.isCut = state.results.isCut;
    GetReplaceWork().Ask(std::move(job));
}

} // namespace

void DrawSearch(App& app) {
    static SearchState state;
    if (!app.HasFolder()) return EmptyState(icon::kFolder, "No folder is open", "Open one to search in its files");
    const float buttons = 3 * Px(metric::kAction) + 3 * Px(metric::kGap);
    const ImVec2 top = ImGui::GetCursorPos();
    ImGui::SetCursorPosY(top.y + Px(metric::kField - metric::kAction) * 0.5f); // in the middle of the field beside it
    if (IconButton("show-replace", state.replaces ? icon::kChevronDown : icon::kChevronRight, "Toggle Replace")) state.replaces = !state.replaces;
    ImGui::SetCursorPos({top.x + Px(metric::kAction) + ImGui::GetStyle().ItemSpacing.x, top.y});
    const float field = ImGui::GetContentRegionAvail().x - buttons;
    if (std::exchange(app.focusSearch, false)) ImGui::SetKeyboardFocusHere();
    if (SearchField("query", "Search", state.query.text, field)) state.quietSince = ImGui::GetTime();
    ImGui::SameLine();
    Toggle("case", "Aa", "Match Case", state.query.matchesCase);
    ImGui::SameLine();
    Toggle("word", icon::kWholeWord, "Match Whole Word", state.query.wholeWord);
    ImGui::SameLine();
    Toggle("regex", ".*", "Use Regular Expression", state.query.isRegex);

    Follow(app, state, GetFileList().Files(app));
    if (state.replaces) DrawReplace(state, field);
    const SearchResults& results = state.results;
    if (state.query.text.empty()) return;
    const std::string found = !results.problem.empty() ? results.problem
                            : results.count            ? std::format("{}{} results in {} files", results.count, results.isCut ? "+" : "", results.files.size())
                                                       : state.searching.IsWorking() || state.query != state.searched ? "Searching..." : "No results found";
    Tinted(found.c_str(), results.problem.empty() ? color::kMuted : color::kRed);
    NameItem(found);

    std::vector<Line> lines;
    for (const FileMatches& file : results.files) {
        lines.push_back({&file, nullptr});
        if (state.closed.contains(file.path)) continue;
        for (const TextMatch& match : file.matches) lines.push_back({&file, &match});
    }
    ImGui::BeginChild("##results");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(lines.size()), Px(metric::kRow));
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ImGui::PushID(i);
            DrawLine(app, state, lines[static_cast<size_t>(i)]);
            ImGui::PopID();
        }
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

} // namespace next
