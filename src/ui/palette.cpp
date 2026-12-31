#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "ui/file_icons.h"
#include "ui/file_list.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr size_t kMaxResults = 60;
constexpr char kCommandMark = '>';
constexpr char kLineMark = ':';

struct Result {
    const char* image = "";
    ImU32 tint = color::kMuted;
    std::string title;
    std::string detail;
    std::string keys;
    std::function<void(App&)> run;
    int score = 0;
};

char Lower(char letter) { return static_cast<char>(std::tolower(static_cast<unsigned char>(letter))); }

/// How well the letters of the query are in the text, in order. 0 when they are not all there. Letters that follow each
/// other, and those at the start of a word, count more.
int Score(std::string_view text, std::string_view query) {
    int score = 1, run = 0;
    size_t at = 0;
    for (const char wanted : query) {
        if (wanted == ' ') continue;
        size_t found = at;
        while (found < text.size() && Lower(text[found]) != Lower(wanted)) ++found;
        if (found == text.size()) return 0;
        run = found == at && at > 0 ? run + 1 : 0;
        const bool isStart = found == 0 || !std::isalnum(static_cast<unsigned char>(text[found - 1])) || (std::isupper(static_cast<unsigned char>(text[found])) && std::islower(static_cast<unsigned char>(text[found - 1])));
        score += 1 + run * 4 + (isStart ? 8 : 0);
        at = found + 1;
    }
    return score;
}

/// The name of a file says more than its folders.
int ScoreFile(const std::string& path, const std::string& query) {
    const std::string name = path.substr(path.rfind('/') + 1);
    if (const int score = Score(name, query)) return 1000 + score * 10 - static_cast<int>(std::min<size_t>(name.size(), 200));
    return Score(path, query);
}

void KeepBest(std::vector<Result>& results) {
    const auto end = results.begin() + static_cast<std::ptrdiff_t>(std::min(results.size(), kMaxResults));
    std::ranges::partial_sort(results, end, [](const Result& a, const Result& b) { return a.score != b.score ? a.score > b.score : a.title < b.title; });
    results.erase(end, results.end());
}

std::vector<Result> FindCommands(App& app, const std::string& query) {
    std::vector<Result> results;
    for (const Command& command : Commands())
        if (const int score = Score(command.title, query); score && IsAvailable(app, command))
            results.push_back({command.icon, color::kMuted, command.title, "", KeysText(command), [id = command.id](App& target) { RunCommand(target, id); }, score});
    for (const PythonTool& tool : app.pythonTools.All(app))
        if (const int score = Score(tool.title, query)) results.push_back({icon::kSquareTerminal, color::kMuted, tool.title, tool.path, "", [path = tool.path](App& target) { RunCommand(target, path); }, score});
    for (const Plugin& plugin : app.plugins.all)
        for (const PluginCommand& command : plugin.commands)
            if (const int score = Score(command.title, query)) results.push_back({icon::kPuzzle, color::kMuted, command.title, plugin.name, "", [id = command.id](App& target) { target.plugins.RunCommand(target, id); }, score});
    for (const ModCommand& command : app.mods.Commands())
        if (const int score = Score(command.title, query)) results.push_back({icon::kZap, color::kMuted, command.title, command.mod, "", [id = command.id](App& target) { RunCommand(target, id); }, score});
    KeepBest(results);
    return results;
}

/// The open tabs come first, and then the files of the folder.
std::vector<Result> FindFiles(App& app, const std::string& query) {
    std::vector<Result> results;
    for (const Document& document : app.documents)
        if (const int score = ScoreFile(document.Name(), query))
            results.push_back({document.icon, document.path.empty() ? color::kMuted : IconOf(document.path).tint, app.TitleOf(document), IsUntitled(document.path) ? "" : document.path, "", [name = document.Name()](App& target) { target.OpenDocument(name); }, score + 5000});
    const std::vector<std::string>& files = GetFileList().Files(app); // asked also without a query, so that they are there after the first letters
    if (!query.empty())
        for (const std::string& path : files) {
            const int score = ScoreFile(path, query);
            if (!score || std::ranges::contains(app.documents, path, &Document::path)) continue;
            results.push_back({IconOf(path).image, IconOf(path).tint, path.substr(path.rfind('/') + 1), path, "", [path](App& target) { target.OpenText(path); }, score});
        }
    KeepBest(results);
    return results;
}

/// In the order of the files and lines, all of them.
std::vector<Result> FindPlaces(const std::vector<FoundPlace>& places, const std::string& query) {
    std::vector<Result> results;
    for (const FoundPlace& place : places)
        if (Matches(place.text, query) || Matches(place.where, query)) results.push_back({icon::kCornerDownRight, color::kMuted, place.text, place.where, "", place.go});
    return results;
}

/// "file:12" goes to the line too.
std::vector<Result> Search(App& app, const std::string& text) {
    if (text.starts_with(kCommandMark)) return FindCommands(app, text.substr(1));
    const size_t mark = text.rfind(kLineMark);
    const int line = mark == std::string::npos ? 0 : std::atoi(text.c_str() + mark + 1);
    const std::string name = line > 0 || mark + 1 == text.size() ? text.substr(0, mark) : text;
    if (name.empty() && mark == 0 && app.HasDocument() && !app.ActiveDocument()->path.empty())
        return {{icon::kCornerDownRight, color::kMuted, line > 0 ? "Go to line " + std::to_string(line) : "Type a line number", "", "", [path = app.ActiveDocument()->path, line](App& target) { target.OpenText(path, line); }, 1}};
    std::vector<Result> results = FindFiles(app, name);
    if (line > 0)
        for (Result& result : results)
            if (!result.detail.empty()) result.run = [path = result.detail, line](App& target) { target.OpenText(path, line); };
    return results;
}

bool DrawResult(const Result& result, bool isCurrent, bool scrollTo) {
    const float width = ImGui::GetContentRegionAvail().x, height = Px(metric::kRow);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::Selectable("##result", isCurrent, 0, {0, height});
    NameItem(result.title);
    if (scrollTo && isCurrent) ImGui::SetScrollHereY(0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float y = from.y + (height - ImGui::GetFontSize()) * 0.5f, end = from.x + width - ImGui::CalcTextSize(result.keys.c_str()).x - Px(8);
    draw->PushClipRect(from, {end - Px(8), from.y + height}, true);
    draw->AddText({from.x + Px(8), y}, result.tint, result.image);
    draw->AddText({from.x + Px(8 + metric::kTwistie), y}, color::kText, result.title.c_str());
    draw->AddText({from.x + Px(16 + metric::kTwistie) + ImGui::CalcTextSize(result.title.c_str()).x, y}, color::kFaint, result.detail.c_str());
    draw->PopClipRect();
    draw->AddText({end, y}, color::kMuted, result.keys.c_str());
    return pressed;
}

} // namespace

void DrawPalette(App& app) {
    static std::string text;
    static int current = 0;
    static bool isFresh = false;
    static std::vector<FoundPlace> places;
    if (app.openPalette) {
        text = std::move(*app.openPalette);
        app.openPalette.reset();
        places = std::exchange(app.foundPlaces, {});
        current = 0;
        isFresh = true;
        ImGui::OpenPopup("##palette");
    }
    const ImGuiViewport* viewport = FrontViewport();
    ImGui::SetNextWindowPos({viewport->Pos.x + viewport->Size.x * 0.5f, viewport->Pos.y + Px(6)}, ImGuiCond_Always, {0.5f, 0});
    ImGui::SetNextWindowSize({std::min(Px(600), viewport->Size.x - Px(32)), Px(440)});
    if (!ImGui::BeginPopup("##palette", ImGuiWindowFlags_NoNavInputs | ImGuiWindowFlags_NoMove)) return;

    if (std::exchange(isFresh, false)) ImGui::SetKeyboardFocusHere();
    if (SearchField("query", places.empty() ? "Search files by name (type > for commands, : to go to a line)" : "References: type to see fewer of them", text, -1)) current = 0;
    // ImGui selects the text of a field that gets the keyboard, and the first letter would take the place of the ">".
    if (ImGui::IsItemActivated())
        if (ImGuiInputTextState* state = ImGui::GetInputTextState(ImGui::GetItemID())) state->ReloadUserBufAndMoveToEnd();
    const std::vector<Result> results = places.empty() ? Search(app, text) : FindPlaces(places, text);
    const int last = static_cast<int>(results.size()) - 1, before = current;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) current = current < last ? current + 1 : 0;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) current = current > 0 ? current - 1 : last;
    current = std::clamp(current, 0, std::max(last, 0));

    const Result* chosen = nullptr;
    ImGui::BeginChild("##results");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    for (int i = 0; i <= last; ++i) {
        ImGui::PushID(i);
        if (DrawResult(results[static_cast<size_t>(i)], i == current, current != before)) chosen = &results[static_cast<size_t>(i)];
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    const bool isAboutFiles = !text.starts_with(kCommandMark) && !text.starts_with(':');
    if (results.empty()) Muted(isAboutFiles && !app.HasFolder() ? "No folder is open" : isAboutFiles && !GetFileList().Version() ? "Reading the files..." : "No matching results");
    ImGui::EndChild();
    if (!results.empty() && (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))) chosen = &results[static_cast<size_t>(current)];
    if (chosen || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (chosen) chosen->run(app);
}

} // namespace next
