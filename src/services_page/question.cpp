#include "services_page/question.h"
#include "agent/assistant.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <ctime>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

/// Seconds that the host may keep the question waiting for news, and before the next try after an error.
constexpr int kWaitsForNews = 30;
constexpr double kTriesAgain = 5;
/// It comes at any moment, so a click that was meant for something else is no answer.
constexpr double kMayBePressed = 0.7;
constexpr int kMostAmount = 1000;

void Line(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

std::string HourOf(int64_t time) {
    const std::time_t seconds = time;
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &seconds);
#else
    ::localtime_r(&seconds, &parts);
#endif
    return std::format("{:02}:{:02}", parts.tm_hour, parts.tm_min);
}

} // namespace

void ServiceQuestion::Refresh(App& app) {
    if (app.link.Now() != HostLink::State::On) return void(m_asked->now = Json::object()); // a host that ended asks again
    if (m_asked->isAsking || ImGui::GetTime() < m_asked->nextTry) return;
    m_asked->isAsking = true;
    app.link.Ask("services.asks", {{"after", m_asked->now.value("version", 0LL)}, {"seconds", kWaitsForNews}}, [asked = std::weak_ptr(m_asked), &host = app.host](Json answer, const std::string& problem) {
        const auto known = asked.lock();
        if (!known) return;
        known->isAsking = false;
        if (problem.empty()) known->now = std::move(answer), host.Wake();
        else known->nextTry = ImGui::GetTime() + kTriesAgain, known->now = Json::object();
    });
}

void ServiceQuestion::Answer(App& app, const std::string& id, const char* answer) {
    m_asked->answered = id, m_asked->problem.clear();
    app.link.Ask("services.allow", {{"id", id}, {"answer", answer}, {"most", m_most}}, [asked = std::weak_ptr(m_asked)](const Json&, const std::string& problem) {
        if (const auto known = asked.lock(); known && !problem.empty()) known->answered.clear(), known->problem = problem;
    });
}

void ServiceQuestion::Draw(App& app) {
    Refresh(app);
    const Json all = m_asked->now.value("asks", Json::array());
    const auto first = std::ranges::find_if(all, [&](const Json& each) { return each["id"] != m_asked->answered; });
    if (first == all.end()) return m_shown.clear(), void(m_asked->problem.clear());
    const Json& question = *first;
    const auto text = [&](const char* name) { return question[name].get<std::string>(); };
    const std::string id = text("id"), price = text("price"), model = text("model");
    if (id != m_shown) {
        m_shown = id, m_shownAt = ImGui::GetTime(), m_most = std::max(question.value("usual", 10), question["count"].get<int>()), m_asked->problem.clear();
        if (GetSettings().On("agent.call") && question["project"] == PathText(app.folder.filename())) app.host.CallPerson();
    }
    constexpr float kWidth = 440, kFromEdge = 16;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    // The question about the trust in a folder comes in the same corner, so this one goes under it.
    const ImGuiWindow* trust = ImGui::FindWindowByName(kTrustNotice);
    const float top = trust && trust->Active ? trust->Pos.y + trust->Size.y + Px(kFromEdge) : viewport->Pos.y + Px(metric::kTitleBar + kFromEdge);
    ImGui::SetNextWindowPos({viewport->Pos.x + viewport->Size.x - Px(kFromEdge), top}, ImGuiCond_Always, {1, 0});
    ImGui::SetNextWindowSize({std::min(Px(kWidth), viewport->Size.x - 2 * Px(kFromEdge)), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kSurface);
    ImGui::Begin(kServiceQuestion, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus);
    Line(std::format("May {} make {}?", text("name"), text("things")), color::kGold);
    Line(text("why") + ".", color::kText);
    Line("Price: " + (price.empty() ? "not known" : price), color::kText);
    ImGui::Spacing();
    Line("Project: " + text("project"), color::kMuted);
    Line(question.contains("sends") ? "Sends: " + text("sends") : "File: " + text("file"), color::kMuted);
    if (!model.empty()) Line("Model: " + model, color::kMuted);
    Line(std::format("Without an answer until {} it is a no.{}", HourOf(question["until"].get<int64_t>()), all.size() > 1 ? std::format(" There are {} questions.", all.size()) : ""), color::kMuted);
    if (!m_asked->problem.empty()) Line(m_asked->problem, color::kGold);
    ImGui::Spacing();
    // Only the person decides, so the buttons are off while an agent has the mouse.
    const bool isNew = ImGui::GetTime() - m_shownAt < kMayBePressed, isOff = IsAgentInput() || isNew;
    if (isNew) app.host.Wake(); // so that the buttons come on by themselves
    const char* answer = nullptr;
    ImGui::BeginDisabled(isOff);
    if (TextButton(icon::kCheck, "Yes, this time")) answer = "once";
    ImGui::SameLine();
    if (TextButton(icon::kX, "No", true)) answer = "no";
    if (TextButton(icon::kCheck, "Yes, today up to")) answer = "today";
    ImGui::SameLine();
    ImGui::SetNextItemWidth(Px(110));
    {
        const FieldRow asHighAsTheButton;
        ImGui::InputInt("##most", &m_most);
    }
    m_most = std::clamp(m_most, question["count"].get<int>(), kMostAmount);
    ImGui::SameLine();
    Muted((text("many") + " in this project").c_str());
    ImGui::EndDisabled();
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (answer && !isOff) Answer(app, id, answer);
}

} // namespace next
