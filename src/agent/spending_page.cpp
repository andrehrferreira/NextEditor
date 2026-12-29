#include "agent/spending_page.h"
#include "agent/assistant.h"
#include "app/app.h"
#include "platform/host.h"
#include "platform/json_text.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <format>
#include <imgui.h>

namespace next {
namespace {

/// Read again after this many seconds.
constexpr int64_t kFresh = 10 * 60;
/// The cache of one hour is offered when it saves at least this part.
constexpr double kWorthIt = 0.05;
/// More than this part written again is marked.
constexpr double kMuchAgain = 0.04;

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kSmallText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

std::string Percent(const SpendingDays& days, double part) { return days.cost > 0 ? std::format("{:.1f}%", days.Share(part) * 100) : "-"; }

void Row(const char* name, const std::string& before, const std::string& now, const char* tip = nullptr, ImU32 tint = color::kText) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn(), Tinted(name, color::kMuted);
    if (tip) Tooltip(tip);
    ImGui::TableNextColumn(), Tinted(before.c_str(), color::kFaint);
    ImGui::TableNextColumn(), Tinted(now.c_str(), tint);
}

void Title(const char* name) {
    ImGui::TableNextRow();
    ImGui::TableNextColumn(), ImGui::Spacing(), Tinted(name, color::kText);
}

Json JsonOf(const SpendingDays& days) {
    return {{"cost", days.cost}, {"written", days.written}, {"read", days.read}, {"output", days.output}, {"agents", days.agents}, {"again", days.again}, {"lost", days.lost}, {"bySize", days.bySize}, {"outputs", days.outputs}, {"hourCache", days.hourCache}, {"requests", days.requests}};
}

} // namespace

void SpendingPage::Open(Assistant& assistant) {
    if (!m_reading.IsWorking() && (!m_spending || Now() - m_time > kFresh)) Read(assistant);
}

void SpendingPage::Read(Assistant& assistant) {
    std::vector<std::filesystem::path> folders;
    for (const auto& account : assistant.shared.accounts.All())
        if (const std::filesystem::path folder = assistant.shared.accounts.FolderOf(*account); !folder.empty() && std::ranges::find(folders, folder) == folders.end()) folders.push_back(folder);
    m_progress = std::make_shared<SpendingProgress>();
    m_reading.Start([folders, project = assistant.Folder(), progress = m_progress] { return ReadSpending(folders, project, Now(), *progress); });
}

void SpendingPage::DrawTable(const SpendingWeeks& weeks) {
    const SpendingDays &before = weeks.before, &now = weeks.now;
    if (!ImGui::BeginTable("##spending", 3, ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("##what", 0, 2.2f), ImGui::TableSetupColumn("##before", 0, 1), ImGui::TableSetupColumn("##now", 0, 1);
    ImGui::PushTextWrapPos(0); // beside a document the columns are narrow
    ImGui::TableNextRow();
    ImGui::TableNextColumn(), ImGui::TableNextColumn(), Tinted("7 days before", color::kFaint);
    ImGui::TableNextColumn(), Tinted("Last 7 days", color::kText);
    const auto part = [&](const char* name, double SpendingDays::*what, const char* tip) { Row(name, Percent(before, before.*what), Percent(now, now.*what), tip); };
    Row("Everything", std::format("{:.1f}M", before.cost / 1e6), std::format("{:.1f}M", now.cost / 1e6), "In tokens of new input, by the price list: written to the cache 1.25, or 2 for an hour, read again 0.05, output 5.\nTo compare, and not a bill: the models are not weighed");
    Row("Written again after a wait", std::format("{}, {} times", Percent(before, before.again), before.lost), std::format("{}, {} times", Percent(now, now.again), now.lost),
        "The cache of an agent ends after 5 minutes without a request, and that of a conversation after 1 hour. Then all is paid again, for 25 times the price of reading it", now.Share(now.again) > kMuchAgain ? color::kGold : color::kGreen);
    part("Agents", &SpendingDays::agents, "The rest is the conversations themselves");
    part("Written to the cache", &SpendingDays::written, "What was new in each request, and what was written again");
    part("Read from the cache", &SpendingDays::read, "The whole conversation, at each step");
    part("Output", &SpendingDays::output, "What the models wrote, with the thinking");
    Title("By the length of the conversation");
    constexpr const char* kSizes[] = {"Under 100k tokens", "100k to 200k", "Over 200k"};
    for (size_t i = 0; i < now.bySize.size(); ++i) Row(kSizes[i], Percent(before, before.bySize[i]), Percent(now, now.bySize[i]));
    Title("Of the output");
    constexpr const char* kOutputs[] = {"Thinking", "Commands", "Files written", "Between agents", "Other tools", "Answers for you", "Text between steps"};
    const auto share = [](const SpendingDays& days, size_t i) {
        double all = 0;
        for (const double each : days.outputs) all += each;
        return all > 0 ? std::format("{:.1f}%", days.outputs[i] / all * 100) : "-";
    };
    for (size_t i = 0; i < now.outputs.size(); ++i) Row(kOutputs[i], share(before, i), share(now, i));
    ImGui::PopTextWrapPos();
    ImGui::EndTable();
}

void SpendingPage::DrawOffer(const SpendingWeeks& weeks) {
    const double saves = -weeks.now.Share(weeks.now.hourCache);
    const bool isOn = GetSettings().On("agent.hour-cache");
    if (m_showsAll || (!isOn && saves < kWorthIt)) return;
    ImGui::Spacing();
    if (isOn) return Wrapped("The agents of this project keep their cache for 1 hour. Settings > Agent turns it off.", color::kFaint);
    Wrapped(std::format("The agents of this project wait much. With a cache of 1 hour, the last 7 days would have cost about {:.0f}% less.", saves * 100), color::kText);
    if (TextButton(icon::kClock, "Keep it for 1 hour in this project")) GetSettings().Of(SettingLayer::Project).insert_or_assign("agent.hour-cache", true);
    Tooltip("From the next start of Claude Code. It costs more to write, so it is not for a project whose agents do not wait");
}

void SpendingPage::Draw(App& app, Assistant& assistant) {
    if (std::optional<Spending> read = m_reading.Take()) m_spending = read, m_time = Now();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##spending-page", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (m_reading.IsWorking()) {
        app.host.Wake(); // a window that sleeps would not see the end
        const double all = static_cast<double>(m_progress->all), read = static_cast<double>(m_progress->read);
        Wrapped(all > 0 ? std::format("Reading the files of Claude Code: {:.1f} of {:.1f} GB", read / 1e9, all / 1e9) : "Looking for the files of Claude Code...", color::kMuted);
    }
    if (m_spending) {
        if (TextButton(m_showsAll ? icon::kFolder : icon::kLayers, m_showsAll ? "Show only this project" : "Show all projects")) m_showsAll = !m_showsAll;
        ImGui::SameLine();
        ImGui::BeginDisabled(m_reading.IsWorking());
        if (TextButton(icon::kRefreshCw, "Read again")) Read(assistant);
        ImGui::EndDisabled();
        ImGui::Spacing();
        const SpendingWeeks& weeks = m_showsAll ? m_spending->all : m_spending->project;
        DrawTable(weeks);
        DrawOffer(weeks);
        ImGui::Spacing();
        Wrapped("From the files that Claude Code keeps on this computer. Only sizes are read, no text, and nothing is sent.", color::kFaint);
    }
    ImGui::EndChild();
}

std::string SpendingPage::State() const {
    if (!m_spending) return "null";
    const auto weeks = [](const SpendingWeeks& each) { return Json{{"now", JsonOf(each.now)}, {"before", JsonOf(each.before)}}; };
    return Json{{"files", m_spending->files}, {"all", weeks(m_spending->all)}, {"project", weeks(m_spending->project)}}.dump();
}

} // namespace next
