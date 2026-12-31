#include "agent/steps_page.h"
#include "agent/accounts.h"
#include "agent/assistant.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/json_text.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <ranges>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kBetweenLooks = 2;
/// Pieces of work that are shown at first, and with so few hand-ins a share says nothing.
constexpr size_t kShownWorks = 12;
constexpr int kEnough = 8;
/// A page as wide as this has the buttons at the right of a row, and a narrow one under it.
constexpr float kWidePage = 520, kButtons = 116, kWidest = 900;
constexpr const char* kOnlyPerson = "Only the person presses this, and an agent uses the mouse or the keys of this window now";

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

void Heading(const char* text) {
    ImGui::Dummy({0, Px(metric::kMargin)});
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

std::string TokensText(int64_t tokens) { return tokens >= 1000 ? std::format("{:.0f}k", static_cast<double>(tokens) / 1000) : std::format("{}", tokens); }

std::string Share(int part, int all) { return std::format("{} of {}", part, all); }

const char* StateText(const StepRecord& record, bool isOther) {
    switch (record.state) {
    case StepState::Checking: return "is looked at now";
    case StepState::Again: return "has to be mended";
    case StepState::Larger: return "a larger model does it now";
    case StepState::Person: return "waits for you";
    case StepState::Open:
        if (isOther) return "accepted, and a file that was written again is compared now";
        return record.by == "earned" ? "accepted without a look, because this step goes well" : record.by == "person" ? "accepted by you" : record.by == "larger" ? "accepted, done by a larger model" : "accepted";
    case StepState::Waits:
    case StepState::None: break;
    }
    return "not handed in yet";
}

ImU32 TintOf(const StepRecord& record, bool isOther) {
    if (record.state == StepState::Open) return isOther ? color::kGold : color::kGreen;
    return record.state == StepState::Again || record.state == StepState::Person || record.state == StepState::Waits ? color::kGold : color::kMuted;
}

std::string TitleOf(const StepList& list, const std::string& name) {
    const Step* step = list.Find(name);
    return step ? step->title : name;
}

std::string WhereIs(const StepList& list, const StepLesson& lesson) {
    const Step* step = list.Find(lesson.step);
    const std::string file = step ? step->directive.substr(0, step->directive.find('#')) : "";
    switch (lesson.state) {
    case StepLesson::State::In: return "In " + file + ", because it happened " + (lesson.count == 2 ? "twice" : std::format("{} times", lesson.count));
    case StepLesson::State::Back: return "Taken back. It does not go in again";
    case StepLesson::State::Out: return "Not put in";
    case StepLesson::State::Counted: break;
    }
    return lesson.count > 1 ? "Goes in when this piece of work is done" : "Happened once. It goes in when it happens again";
}

/// The rows of one part, with a column for the buttons when there is room for it.
bool BeginRows(const char* id, bool isWide) {
    if (!ImGui::BeginTable(id, isWide ? 2 : 1, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("What", ImGuiTableColumnFlags_WidthStretch);
    if (isWide) ImGui::TableSetupColumn("Buttons", ImGuiTableColumnFlags_WidthFixed, Px(kButtons));
    return true;
}

} // namespace

void StepsPage::Look(App& app) {
    if (std::optional<Numbers> read = m_reading.Take()) m_numbers = std::move(*read);
    if (m_reading.IsWorking()) app.host.WakeIn(0.1);
    if (ImGui::GetTime() < m_next) return;
    m_next = ImGui::GetTime() + kBetweenLooks;
    Steps& steps = app.supervisor.steps;
    m_steps = &steps;
    m_other.clear();
    for (const auto& [work, records] : steps.All())
        for (const auto& [step, record] : records)
            if (record.state == StepState::Open && !steps.IsOpen(work, step)) m_other.emplace(work, step);
    if (!m_other.empty()) m_next = ImGui::GetTime() + 0.5, app.host.WakeIn(0.5);
    const fs::path file = steps.NumbersFile();
    std::error_code problem;
    const auto time = fs::last_write_time(file, problem);
    if (problem || (time == m_time && file == m_file) || m_reading.IsWorking()) return;
    m_time = time, m_file = file;
    m_reading.Start([file, project = steps.Project()] {
        Numbers numbers;
        numbers.counts = CountSteps(ReadFile(file), project, &numbers.corrected);
        return numbers;
    });
}

bool StepsPage::DrawButton(const char* icon, const char* text, const std::string& name) {
    ImGui::BeginDisabled(m_isOnlyPerson);
    const bool isPressed = TextButton(icon, text, false, Px(kButtons)) && !m_isOnlyPerson;
    ImGui::EndDisabled();
    NameItem(name); // before the tooltip, whose text is an item too
    if (m_isOnlyPerson) Tooltip(kOnlyPerson);
    return isPressed;
}

void StepsPage::Draw(App& app) {
    Look(app);
    m_isOnlyPerson = IsAgentInput() || app.board.IsDriven();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##steps-page", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const float width = ImGui::GetContentRegionAvail().x;
    m_isWide = width >= Px(kWidePage);
    ImGui::BeginChild("Steps", {std::min(width, Px(kWidest)), 0}, ImGuiChildFlags_AutoResizeY);
    const Steps& steps = app.supervisor.steps;
    Wrapped("A larger model looks at each step of a smaller one, and the next step stays shut until it is good.", color::kMuted);
    if (!steps.HasList()) {
        ImGui::Spacing();
        Wrapped("This project has no steps. A file .nexteditor/steps.json lists them, and docs/specs/supervisor.md of NextEditor shows its form.", color::kFaint);
    } else {
        DrawChecks(app);
        DrawLessons(app);
        DrawWorks(app);
        DrawNumbers(app);
    }
    ImGui::EndChild();
    ImGui::EndChild();
}

void StepsPage::DrawChecks(App& app) {
    const Steps& steps = app.supervisor.steps;
    Settings& settings = GetSettings();
    const Supervisor::Level level = Supervisor::LevelNow();
    const bool isOff = level == Supervisor::Level::Off;
    ImGui::Spacing();
    Wrapped(isOff ? "The checks are off, and nothing is shut." : std::format("{} of {:.0f} checks today, by {}. One costs about 15 thousand tokens of your plan.{}", steps.ChecksToday(), settings.Number("agent.supervisor-most"), settings.Text("agent.supervisor-model"), level == Supervisor::Level::Advise ? " They only advise, and nothing is shut." : ""),
            isOff ? color::kGold : color::kText);
    if (DrawButton(isOff ? icon::kPlay : icon::kCircleStop, isOff ? "Check again" : "Stop checking", isOff ? "Check again" : "Stop checking")) settings.Of(SettingLayer::Editor).insert_or_assign("agent.supervisor", isOff ? "On" : "Off");
    if (!steps.List().problem.empty()) Wrapped(".nexteditor/steps.json is wrong: " + steps.List().problem, color::kGold);
    else if (steps.MustAsk()) Wrapped("The list of steps, or a file that it names, is new or was changed. The Board asks you about it at the next hand-in, and no lesson goes in before.", color::kGold);
    if (!m_problem.empty()) Wrapped(m_problem, color::kGold);
}

void StepsPage::DrawLessons(App& app) {
    Steps& steps = app.supervisor.steps;
    Heading("What was learned");
    if (steps.Lessons().empty()) return Wrapped("Nothing yet. A fault that was mended twice becomes a line in the directive of its step.", color::kFaint, metric::kSmallText);
    Wrapped("A line that a larger model wrote after a check. It gives no permission, and each one can be taken back.", color::kMuted, metric::kSmallText);
    std::pair<std::string, std::string> back;
    if (BeginRows("##lessons", m_isWide)) {
        for (const StepLesson& lesson : steps.Lessons() | std::views::reverse) {
            ImGui::PushID((lesson.step + "|" + lesson.title).c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            Wrapped(lesson.line, lesson.state == StepLesson::State::In ? color::kText : color::kMuted);
            Wrapped(TitleOf(steps.List(), lesson.step) + ": " + lesson.title, color::kMuted, metric::kSmallText);
            Wrapped(WhereIs(steps.List(), lesson), lesson.state == StepLesson::State::In ? color::kGreen : color::kFaint, metric::kSmallText);
            if (!lesson.fault.empty()) Wrapped("From " + lesson.work + ": " + lesson.fault, color::kFaint, metric::kSmallText);
            if (!lesson.why.empty()) Wrapped(lesson.why, color::kGold, metric::kSmallText);
            if (m_isWide) ImGui::TableNextColumn();
            if (lesson.state == StepLesson::State::In && DrawButton(icon::kUndo2, "Take back", "Take back " + lesson.title)) back = {lesson.step, lesson.title};
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!back.second.empty()) m_problem = steps.TakeBack(back.first, back.second) ? "" : "The line could not be taken out now. Try again in a moment.";
}

void StepsPage::DrawWorks(App& app) {
    const Steps& steps = app.supervisor.steps;
    Heading("The work");
    std::vector<std::pair<int64_t, std::string>> works;
    for (const auto& [work, records] : steps.All()) {
        int64_t when = 0;
        for (const auto& [step, record] : records) when = std::max(when, record.when);
        works.emplace_back(when, work);
    }
    if (works.empty()) return Wrapped("Nothing was handed in yet.", color::kFaint, metric::kSmallText);
    std::ranges::sort(works, std::greater());
    const size_t shown = m_showsAll ? works.size() : std::min(works.size(), kShownWorks);
    if (BeginRows("##works", m_isWide)) {
        for (const auto& [when, work] : works | std::views::take(shown))
            for (const Step& step : steps.List().steps) {
                const StepRecord* record = steps.Find(work, step.name);
                DrawStep(app, work, step, record ? *record : StepRecord());
            }
        ImGui::EndTable();
    }
    if (works.size() > kShownWorks && TextButton(m_showsAll ? icon::kChevronDown : icon::kChevronRight, std::format("{} more", works.size() - kShownWorks).c_str())) m_showsAll = !m_showsAll;
    if (const Press pressed = std::exchange(m_pressed, {}); !pressed.step.empty()) {
        const bool isKept = app.supervisor.PersonSays(app, pressed.work, pressed.step, pressed.isYes, "");
        if (isKept) app.board.Withdraw(Supervisor::QuestionOf(pressed.work, pressed.step));
        m_problem = isKept ? "" : "It could not be written now. Try again in a moment.";
        m_next = 0;
    }
}

void StepsPage::DrawStep(App& app, const std::string& work, const Step& step, const StepRecord& record) {
    const bool isOther = m_other.contains({work, step.name});
    ImGui::PushID((work + "|" + step.name).c_str());
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    Wrapped(work + ": " + step.title, record.state == StepState::None ? color::kMuted : color::kText);
    const std::string waits = record.state == StepState::Waits ? "waits for the check until " + ClockText(record.until) : StateText(record, isOther);
    Wrapped(record.tries ? std::format("{}, {} before", waits, record.tries == 1 ? "1 try" : std::format("{} tries", record.tries)) : waits, TintOf(record, isOther), metric::kSmallText);
    if (record.state != StepState::Open && !record.faults.empty())
        for (const std::string& fault : record.faults.back()) Wrapped("- " + fault, color::kMuted, metric::kSmallText);
    PushText(nullptr, metric::kSmallText);
    for (const HandedFile& file : record.files) {
        ImGui::PushID(file.path.c_str());
        const float width = std::max(1.0f, std::min(ImGui::CalcTextSize(file.path.c_str()).x, ImGui::GetContentRegionAvail().x));
        const ImVec2 start = ImGui::GetCursorPos();
        const bool isPressed = ImGui::InvisibleButton("##file", {width, ImGui::GetTextLineHeight()});
        const bool isOver = ImGui::IsItemHovered();
        NameItem("Open " + file.path);
        if (isOver) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        Tooltip(file.path.c_str());
        ImGui::SetCursorPos(start);
        ClippedText(file.path.c_str(), width + 1, isOver ? color::kText : color::kBlue);
        if (isPressed) OpenLink(app, file.path);
        ImGui::PopID();
    }
    ImGui::PopFont();
    if (m_isWide) ImGui::TableNextColumn();
    const std::string name = std::format("{} of {}", step.title, work);
    const bool mayOpen = record.state == StepState::Person || (record.state == StepState::Again && !record.files.empty());
    if (mayOpen && DrawButton(icon::kCheck, "Accept", "Accept " + name)) m_pressed = {work, step.name, true};
    if ((record.state == StepState::Person || record.state == StepState::Open) && DrawButton(icon::kRotateCcw, "Do it again", "Again " + name)) m_pressed = {work, step.name, false};
    ImGui::PopID();
}

void StepsPage::DrawNumbers(const App& app) {
    const StepList& list = app.supervisor.steps.List();
    Heading("How it goes");
    bool isEmpty = true;
    for (const Step& step : list.steps)
        for (const StepCount& count : m_numbers.counts) {
            if (count.step != step.name) continue;
            isEmpty = false;
            Wrapped(std::format("{} by {}", step.title, count.worker), color::kText);
            std::string text = std::format("Good at the first try: {}", Share(count.first, count.handed));
            if (count.handedNow < count.handed) text += std::format(", and {} since the directive changed", Share(count.firstNow, count.handedNow));
            if (count.handedNow < kEnough) text += ". Too few to know";
            Wrapped(text, color::kMuted, metric::kSmallText);
            text = std::format("{}, {} tokens in, {} out", count.checks == 1 ? "1 check" : std::format("{} checks", count.checks), TokensText(count.in), TokensText(count.out));
            if (count.cost > 0) text += std::format(", worth ${:.2f}", count.cost);
            if (count.unchecked) text += count.unchecked == 1 ? ". 1 piece needed no look" : std::format(". {} pieces needed no look", count.unchecked);
            Wrapped(text, color::kFaint, metric::kSmallText);
            ImGui::Spacing();
        }
    if (isEmpty) return Wrapped("No numbers yet.", color::kFaint, metric::kSmallText);
    if (m_numbers.corrected) Wrapped(m_numbers.corrected == 1 ? "You opened 1 accepted step again." : std::format("You opened {} accepted steps again.", m_numbers.corrected), color::kMuted, metric::kSmallText);
    Wrapped("After 8 good ones in a row a larger model looks only at each third piece. It always looks at a piece that failed before, after a change of the directive, and where you want to say yes yourself.", color::kFaint, metric::kSmallText);
}

std::string StepsPage::State() const {
    if (!m_steps) return "null";
    Json lessons = Json::array(), counts = Json::array();
    for (const StepLesson& lesson : m_steps->Lessons()) lessons.push_back({{"title", lesson.title}, {"where", WhereIs(m_steps->List(), lesson)}, {"why", lesson.why}, {"count", lesson.count}});
    for (const StepCount& count : m_numbers.counts) counts.push_back({{"step", count.step}, {"worker", count.worker}, {"first", count.first}, {"handed", count.handed}, {"unchecked", count.unchecked}});
    return Json{{"lessons", lessons}, {"counts", counts}, {"corrected", m_numbers.corrected}, {"works", m_steps->All().size()}, {"wide", m_isWide}, {"asks", m_steps->MustAsk()}}.dump();
}

} // namespace next
