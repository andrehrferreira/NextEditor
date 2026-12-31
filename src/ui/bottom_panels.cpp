#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "code/editor_code.h"
#include "ui/file_icons.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <iterator>

namespace next {
namespace {

struct Look {
    const char* image;
    ImU32 tint;
};

Look LookOf(LogLevel level) {
    switch (level) {
    case LogLevel::Warning: return {icon::kTriangleAlert, color::kGold};
    case LogLevel::Error: return {icon::kCircleX, color::kRed};
    default: return {icon::kInfo, color::kMuted};
    }
}

} // namespace

void DrawProblems(App& app) {
    bool hasAny = false;
    std::string file;
    int line = 0;
    for (const LanguageServers::Notice& notice : app.servers.Notices()) {
        constexpr const char* kTrust = "Trust This Folder...";
        const float button = notice.isTrust ? ImGui::CalcTextSize(kTrust).x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x : 0;
        ClippedText(notice.text.c_str(), std::max(1.0f, ImGui::GetContentRegionAvail().x - button), color::kMuted); // the mouse over it shows all
        NameItem(notice.text);
        if (!notice.isTrust) continue;
        ImGui::SameLine();
        ImGui::PushID(notice.text.c_str());
        if (ImGui::SmallButton(kTrust)) RunCommand(app, "agent.trust");
        ImGui::PopID();
    }
    for (const Document& document : app.documents) {
        const CodeEditor* code = dynamic_cast<const CodeEditor*>(document.editor.get());
        if (!code || code->Problems().empty()) continue;
        hasAny = true;
        ImGui::PushID(document.path.c_str());
        Tinted(IconOf(document.file).image, IconOf(document.file).tint);
        ImGui::SameLine();
        ImGui::TextUnformatted(document.file.c_str());
        ImGui::SameLine();
        Muted(document.path.c_str());
        for (size_t i = 0; i < code->Problems().size(); ++i) {
            const CodeProblem& problem = code->Problems()[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::Indent(Px(metric::kTwistie));
            if (problem.level == ProblemLevel::Error) Tinted(icon::kCircleX, color::kRed);
            else if (problem.level == ProblemLevel::Warning) Tinted(icon::kTriangleAlert, color::kGold);
            else Tinted(icon::kInfo, color::kBlue);
            ImGui::SameLine();
            if (ImGui::Selectable(std::format("{}   {} [Ln {}]", problem.text, problem.source, problem.line).c_str())) file = document.path, line = problem.line;
            ImGui::Unindent(Px(metric::kTwistie));
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::PushTextWrapPos(0);
    if (!hasAny) Muted("No problems have been detected in the open files.");
    ImGui::PopTextWrapPos();
    if (!file.empty()) app.OpenText(file, line);
}

void DrawOutput(App& app) {
    static std::string filter;
    static bool shown[3] = {true, true, true};
    static long long drawnLines = 0;
    SearchField("filter", "Filter", filter, Px(280));
    constexpr const char* kNames[] = {"Information", "Warnings", "Errors"};
    for (int i = 0; i < 3; ++i) {
        ImGui::SameLine();
        if (IconButton(kNames[i], LookOf(static_cast<LogLevel>(i)).image, kNames[i], shown[i])) shown[i] = !shown[i];
    }
    ImGui::SameLine();
    if (IconButton("clear", icon::kTrash2, "Clear Output")) app.log.clear();

    ImGui::BeginChild("##lines");
    PushText(GetFonts().mono, metric::kSmallText);
    std::string file;
    int place = 0;
    for (const LogLine& line : app.log) {
        if (!shown[static_cast<int>(line.level)] || !(Matches(line.text, filter) || Matches(line.source, filter))) continue;
        Tinted(line.time.c_str(), color::kFaint);
        ImGui::SameLine(Px(72));
        Tinted(line.source.c_str(), color::kMuted);
        ImGui::SameLine(Px(170));
        Tinted(line.text.c_str(), line.level == LogLevel::Info ? color::kText : LookOf(line.level).tint);
        if (line.file.empty()) continue;
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsItemClicked()) file = line.file, place = line.line;
    }
    ImGui::PopFont();
    if (std::exchange(drawnLines, app.NextMessage()) != app.NextMessage()) ImGui::SetScrollHereY(1);
    ImGui::EndChild();
    if (!file.empty()) app.OpenText(file, place);
}

} // namespace next
