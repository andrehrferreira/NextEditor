#include "team_page/lending_parts.h"
#include "app/app.h"
#include "ui/widgets.h"
#include <algorithm>
#include <ctime>

namespace next {
namespace {

/// Less room than this for the texts beside a button, and the button goes under them.
constexpr float kLeastText = 220;

} // namespace

std::string WhenText(int64_t time) {
    const std::time_t seconds = time, now = std::time(nullptr);
    std::tm then{}, today{};
#ifdef _WIN32
    localtime_s(&then, &seconds), localtime_s(&today, &now);
#else
    ::localtime_r(&seconds, &then), ::localtime_r(&now, &today);
#endif
    char text[32] = {};
    std::strftime(text, sizeof text, then.tm_yday == today.tm_yday && then.tm_year == today.tm_year ? "%H:%M" : "%Y-%m-%d %H:%M", &then);
    return text;
}

std::string EndText(const std::string& end, bool isMine) {
    if (end == "made") return "made";
    if (end == "failed") return "failed";
    if (end == "by-time") return "took too long";
    if (end == "stopped") return isMine ? "stopped on this PC" : "stopped on that PC";
    if (end == "given-up") return "given up";
    if (end == "refused") return "refused";
    if (end == "taken-out") return "left the team";
    return "cut off";
}

bool IsMe(const App& app, const std::string& id) {
    return std::ranges::any_of(app.team.Board().value("people", Json::array()), [&](const Json& each) { return each["person"] == id && each.value("isMe", false); });
}

void LendingParts::Line(const std::string& text, ImU32 tint) {
    shown.push_back(text);
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void LendingParts::Heading(const char* text) {
    ImGui::Spacing();
    Line(text, color::kMuted);
    ImGui::Separator();
}

bool LendingParts::Row(const std::string& name, const std::string& text, ImU32 tint, const char* image, const char* button, bool isOn) {
    const float from = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x, right = TextButtonWidth(image, button), left = width - right - Px(metric::kMargin);
    const bool isBeside = left >= Px(kLeastText);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(from + (isBeside ? left : width));
    Line(name, color::kText);
    Line(text, tint);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    if (isBeside) ImGui::SameLine(from + width - right);
    ImGui::BeginDisabled(!isOn);
    const bool isPressed = TextButton(image, button);
    ImGui::EndDisabled();
    return isPressed;
}

} // namespace next
