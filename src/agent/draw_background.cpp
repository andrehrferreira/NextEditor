#include "agent/assistant_view.h"
#include "agent/conversation.h"
#include "platform/files.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <cmath>
#include <filesystem>
#include <imgui_internal.h>

namespace next {
namespace {

using State = BackgroundTask::State;

constexpr float kSide = 16; // as in the conversation
/// The output that is open is looked at this often, in seconds.
constexpr double kReadEvery = 0.5;

std::string NameOf(const BackgroundTask& task) { return task.about.empty() ? "A command" : task.about; }
bool IsQuiet(const BackgroundTask& task) { return !task.ended && StateText(task).starts_with("No output"); }
ImU32 TintOf(const BackgroundTask& task) { return task.state == State::Failed ? color::kRed : task.state == State::Done ? color::kGreen : IsQuiet(task) ? color::kGold : color::kMuted; }

} // namespace

void AssistantView::DrawTaskRow(Conversation& tab, const BackgroundTask& task, float width, float height, bool isInColumn) {
    const bool hasStop = !task.ended && task.canStop;
    // The same room as in the row of an agent, so that the times stand in one line.
    const float side = Px(6), stop = Px(metric::kAction), text = Px(24), buttons = (isInColumn ? stop : 0) + (hasStop ? stop : 0) + (isInColumn && hasStop ? Px(2) : 0);
    const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + width, from.y + height};
    const std::string name = NameOf(task), state = StateText(task), time = LongText(SecondsOf(task));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ImGui::InvisibleButton("##open", {width - buttons - Px(metric::kGap), height})) m_task = task, m_taskText.clear(), m_taskSize = 0, m_taskLooks = 0, m_taskPlace = {}, m_page = Page::Task;
    NameItem(name);
    Tooltip((name + "\n" + state + ", " + time + "\nClick to see what it writes").c_str());
    if (ImGui::IsItemHovered()) draw->AddRectFilled({from.x - side, from.y}, {to.x + side, to.y}, color::kHover, Px(metric::kSmallCorner));
    const float right = to.x - buttons - Px(metric::kGap), first = from.y + Px(2), second = first + Px(metric::kLine);
    const char* const image = task.state == State::Done ? icon::kCircleCheck : task.state == State::Failed ? icon::kCircleX : task.state == State::Stopped ? icon::kSquare : icon::kTerminal;
    const ImVec2 center{from.x + Px(9), first + Px(metric::kLine) / 2};
    PushText(nullptr, task.ended ? metric::kText : metric::kTinyText);
    const ImVec2 size = ImGui::CalcTextSize(image);
    draw->AddText({ImFloor(center.x - size.x / 2), ImFloor(center.y - size.y / 2)}, TintOf(task), image);
    ImGui::PopFont();
    if (!task.ended && !task.isStopping) { // the same line that turns around the face of an agent
        const float turn = static_cast<float>(std::fmod(ImGui::GetTime() * 5, 2 * IM_PI));
        draw->PathArcTo(center, Px(10), turn, turn + 1.8f);
        draw->PathStroke(brand::kCyan, 0, Px(1.5f));
    }
    PushText(nullptr, metric::kSmallText);
    const float timeFrom = right - ImGui::CalcTextSize(time.c_str()).x;
    draw->AddText({timeFrom, first + ImFloor((Px(metric::kLine) - ImGui::GetFontSize()) / 2)}, color::kFaint, time.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, TintOf(task));
    ImGui::RenderTextEllipsis(draw, {from.x + text, second}, {right, to.y}, right, state.c_str(), nullptr, nullptr);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    const float nameTo = timeFrom - Px(metric::kMargin);
    ImGui::RenderTextEllipsis(draw, {from.x + text, first + ImFloor((Px(metric::kLine) - ImGui::GetFontSize()) / 2)}, {nameTo, second}, nameTo, name.c_str(), nullptr, nullptr);
    ImGui::SetCursorScreenPos({to.x - stop, from.y + ImFloor((height - stop) / 2)});
    if (hasStop && IconButton("stop", icon::kSquare, "Stop this command", false, !task.isStopping)) tab.StopTask(std::string(task.id));
    ImGui::SetCursorScreenPos({from.x, to.y});
}

void AssistantView::DrawTask(Conversation& tab) {
    const BackgroundTask* const now = tab.Lines().Background().Find(m_task.id);
    if (now) m_task = *now;
    if (!m_task.file.empty() && ImGui::GetTime() >= m_taskLooks) {
        m_taskLooks = ImGui::GetTime() + kReadEvery;
        std::error_code problem;
        const uintmax_t size = std::filesystem::file_size(PathFrom(m_task.file), problem);
        if (!problem && size != m_taskSize) m_taskSize = size, m_taskText = EndOfOutput(m_task.file);
    }
    const float side = Px(kSide), whole = ImGui::GetContentRegionAvail().x;
    const ImVec2 button{whole - Px(metric::kAction) - Px(metric::kMargin), ImGui::GetCursorPosY() + Px((metric::kPanelTitle - metric::kAction) / 2 - 1)};
    DrawPageTitle(NameOf(m_task).c_str());
    if (now && !now->ended && now->canStop) {
        const ImVec2 back = ImGui::GetCursorPos();
        ImGui::SetCursorPos(button);
        if (IconButton("stop", icon::kSquare, "Stop this command", false, !now->isStopping)) tab.StopTask(std::string(now->id));
        ImGui::SetCursorPos(back);
    }
    // Without an end it went away with its process.
    const std::string state = now || m_task.ended ? LongText(SecondsOf(m_task)) + "   " + StateText(m_task) : "It ended with its process";
    ImGui::SetCursorPosX(side);
    PushText(nullptr, metric::kSmallText);
    ClippedText(state.c_str(), whole - 2 * side, now || m_task.ended ? TintOf(m_task) : color::kMuted);
    ImGui::PopFont();
    Place& place = m_taskPlace;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##task", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const bool wentUp = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::GetIO().MouseWheel > 0, isDragging = ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
    if (wentUp || isDragging) place.isAtEnd = false;
    if (!wentUp && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - Px(4)) place.isAtEnd = true;
    place.page.Begin();
    ImGui::SetCursorPos({side, Px(metric::kMargin)});
    const float width = ImGui::GetContentRegionAvail().x - side;
    if (m_taskText.empty()) place.page.Draw({{.text = m_task.canStop ? "It wrote nothing yet" : "Its agent does not tell what it writes", .tint = color::kFaint, .size = metric::kSmallText}}, width);
    else place.page.Draw({{.text = m_taskText, .tint = color::kMuted, .face = GetFonts().mono, .size = metric::kSmallText}}, width);
    ImGui::Dummy({0, Px(20)});
    place.page.End();
    if (place.isAtEnd) ImGui::SetScrollHereY(1);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) && place.page.HasSelection()) place.page.Copy();
    ImGui::EndChild();
}

} // namespace next
