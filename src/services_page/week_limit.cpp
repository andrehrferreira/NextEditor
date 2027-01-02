#include "services_page/week_limit.h"
#include "app/app.h"
#include "app/hands.h"
#include "services_page/key_import.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <ctime>
#include <format>
#include <imgui.h>
#include <initializer_list>
#include <misc/cpp/imgui_stdlib.h>
#include <ranges>
#include <utility>
#include <vector>

namespace next {
namespace {

constexpr float kBarWidth = 60, kBarHeight = 6, kFieldWidth = 90;
constexpr double kNearly = 0.9;
constexpr const char* kDollars = "dollars"; // the kind of a limit of money, as in nexthost/services/ceiling.h

/// Of one kind of work, or the money of all of them.
double UsedIn(const Json& weeks, const std::string& week, const std::string& service, const std::string& kind) {
    const Json kinds = weeks.value(week, Json::object()).value(service, Json::object());
    if (kind != kDollars) return kinds.value(kind, Json::object()).value("things", 0.0);
    double sum = 0;
    for (const Json& each : kinds) sum += each.value(kDollars, 0.0);
    return sum;
}

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

/// The one of now, as the host names it.
std::string WeekIn(const Json& board) { return std::to_string(board.value("week", int64_t{0})); }

/// The host asks the window if the person pressed, and a window with this off answers nobody.
bool CanAsk() { return GetSettings().On("remote.enabled"); }

/// "21 Dec".
std::string DayText(const std::string& week) {
    const std::time_t seconds = std::strtoll(week.c_str(), nullptr, 10);
    std::tm day{};
#ifdef _WIN32
    localtime_s(&day, &seconds);
#else
    ::localtime_r(&seconds, &day);
#endif
    char month[16] = {};
    std::strftime(month, sizeof month, "%b", &day);
    return std::format("{} {}", day.tm_mday, std::string(month)); // the array itself would be written with its zeros
}

} // namespace

std::string WeekLimit::NumberText(double number, bool isMoney) {
    if (isMoney) return std::format("${:.2f}", number);
    if (number >= 1e6) return std::format("{}M", std::floor(number / 1e4) / 100);
    const int whole = static_cast<int>(number);
    return whole < 1000 ? std::to_string(whole) : std::format("{},{:03}", whole / 1000, whole % 1000);
}

bool WeekLimit::TakePress(const std::string& number) {
    if (number.empty() || number != m_said->press) return false;
    m_said->press.clear();
    return true;
}

Json WeekLimit::State() const { return {{"edited", m_edited}, {"problem", m_said->problem}}; }

void WeekLimit::Set(App& app, const std::string& service, const std::string& kind, double most) {
    if (IsAgentInput() || isDriven) return;
    m_said = std::make_shared<Said>();
    m_said->press = NewPress();
    Json asked = {{"service", service}, {"kind", kind}, {"press", m_said->press}};
    if (most >= 0) asked["most"] = most;
    app.link.Ask("services.limit", std::move(asked), [said = m_said](const Json&, const std::string& problem) { said->press.clear(), said->problem = problem; });
}

bool WeekLimit::IsReached(const Json& board, const std::string& service, const std::string& kind) {
    const Json limits = board["services"][service].value("limits", Json::object()), weeks = board.value("weeks", Json::object());
    const std::string week = WeekIn(board);
    return std::ranges::any_of(std::initializer_list<std::string>{kind, kDollars}, [&](const std::string& each) { return limits.contains(each) && UsedIn(weeks, week, service, each) >= limits[each].get<double>(); });
}

bool WeekLimit::IsKnown(const Json& board, const std::string& service) {
    return !board["services"][service].value("limits", Json::object()).empty() || board.value("weeks", Json::object()).value(WeekIn(board), Json::object()).contains(service);
}

void WeekLimit::DrawWhyOff() {
    if (CanAsk()) return;
    Wrapped("To set a limit for a week, turn on the setting \"Let other programs control the editor\": with it off, NextEditor cannot make sure that it was you who pressed the button.", color::kGold);
    ImGui::BeginDisabled(IsAgentInput());
    if (TextButton(icon::kPower, "Turn it on")) GetSettings().layers.editor["remote.enabled"] = true;
    ImGui::EndDisabled();
}

void WeekLimit::Draw(App& app, const Json& board, const std::string& service, const std::string& kind, const std::string& unit) {
    const bool isMoney = unit == kDollarUnit;
    const Json limits = board["services"][service].value("limits", Json::object()), weeks = board.value("weeks", Json::object());
    const std::string week = WeekIn(board), place = service + " " + kind;
    const bool isLimited = limits.contains(kind), isEdited = m_edited == place;
    const double used = UsedIn(weeks, week, service, kind), most = isLimited ? limits[kind].get<double>() : 0;
    const float gap = Px(metric::kMargin);
    const FieldRow field; // the words are on the line of the button
    ImGui::PushID(kind.c_str());
    ImGui::AlignTextToFramePadding();
    if (isEdited) {
        DrawField(app, service, kind, unit);
        ImGui::PopID();
        return;
    }
    const double part = !isLimited ? 0 : most > 0 ? std::min(1.0, used / most) : 1;
    if (isLimited) {
        const ImVec2 from = ImGui::GetCursorScreenPos(), to = {from.x + Px(kBarWidth), from.y + (ImGui::GetFrameHeight() + Px(kBarHeight)) / 2};
        const ImVec2 top = {from.x, to.y - Px(kBarHeight)};
        ImGui::GetWindowDrawList()->AddRectFilled(top, to, color::kFaint, Px(kBarHeight) / 2);
        if (part > 0) ImGui::GetWindowDrawList()->AddRectFilled(top, {from.x + Px(kBarWidth) * static_cast<float>(part), to.y}, part >= 1 ? color::kRed : part >= kNearly ? color::kGold : color::kGreen, Px(kBarHeight) / 2);
        ImGui::Dummy({Px(kBarWidth), ImGui::GetFrameHeight()});
        ImGui::SameLine(0, gap);
    }
    const std::string things = isMoney ? "" : " " + unit;
    Tinted((isLimited ? std::format("{} of {}{}", NumberText(used, isMoney), NumberText(most, isMoney), things) : std::format("{}{} this week", NumberText(used, isMoney), things)).c_str(), part >= 1 ? color::kGold : color::kMuted);
    std::string before;
    std::vector<std::string> old;
    for (const auto& [each, of] : weeks.items())
        if (each != week && UsedIn(weeks, each, service, kind) > 0) old.push_back(each);
    std::ranges::sort(old, std::greater<>());
    for (const std::string& each : old) before += std::format("\n{}: {}", DayText(each), NumberText(UsedIn(weeks, each, service, kind), isMoney));
    Tooltip(((part >= 1 ? "Nothing more goes to this service until Monday, or until you change the limit.\n" : "") + std::string("What the editor used since Monday. What others use with this key is not in it.") + (before.empty() ? "" : "\nThe weeks before, by their Monday:" + before)).c_str());
    ImGui::SameLine(0, gap);
    ImGui::BeginDisabled(!CanAsk());
    if (TextButton(icon::kPencil, isLimited ? "Change the limit" : "Set a limit")) m_edited = place, m_isNew = true, m_text = !isLimited ? "" : isMoney ? std::format("{:.2f}", most) : std::format("{:.0f}", most);
    ImGui::EndDisabled();
    ImGui::PopID();
}

void WeekLimit::DrawField(App& app, const std::string& service, const std::string& kind, const std::string& unit) {
    const bool isMoney = unit == kDollarUnit;
    const float gap = Px(metric::kMargin);
    Muted(isMoney ? "At most US$" : "At most");
    ImGui::SameLine(0, gap);
    ImGui::SetNextItemWidth(Px(kFieldWidth));
    if (std::exchange(m_isNew, false)) ImGui::SetKeyboardFocusHere();
    const bool isEntered = ImGui::InputText("##most", &m_text, ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue);
    const bool isLeft = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    Tooltip("In a week. Empty for no limit");
    ImGui::SameLine(0, gap);
    if (!isMoney) Muted(unit.c_str()), ImGui::SameLine(0, gap);
    double typed = -1;
    const bool isNumber = m_text.empty() || (std::from_chars(m_text.data(), m_text.data() + m_text.size(), typed).ptr == m_text.data() + m_text.size() && typed >= 0);
    ImGui::BeginDisabled(!isNumber || !CanAsk());
    const bool isKept = TextButton(icon::kCheck, "Keep the limit", true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (IconButton("leave", icon::kX, "Leave it as it was") || isLeft) m_edited.clear();
    else if ((isKept || isEntered) && isNumber && CanAsk()) Set(app, service, kind, typed), m_edited.clear();
}

} // namespace next
