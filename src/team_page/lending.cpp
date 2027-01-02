#include "team_page/lending.h"
#include "app/app.h"
#include "platform/host.h"
#include "services_page/services_page.h"
#include "team_page/page_parts.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace next {
namespace {

/// Seconds between two questions for the list, and for a history, while somebody looks.
constexpr double kSeen = 1, kPastSeen = 10;
/// What a person gets when nobody chose yet, in minutes, and the most that the host takes.
constexpr int kDay = 60, kWeek = 180, kMostDay = 24 * 60, kMostWeek = 7 * kMostDay;

std::string MinutesText(double minutes) {
    if (minutes <= 0) return "0 minutes"; // it never began, or ended after some seconds
    if (minutes < 1) return "under a minute";
    const long long whole = std::llround(minutes);
    return std::format("{} {}", whole, whole == 1 ? "minute" : "minutes");
}

/// Of what was used, so that what is left is never said too large.
long long Up(double minutes) { return static_cast<long long>(std::ceil(minutes)); }

/// Whole minutes that somebody typed, -1 when it is something else.
int MinutesIn(const std::string& text) {
    const size_t first = text.find_first_not_of(' '), last = text.find_last_not_of(' ');
    if (first == std::string::npos || last - first > 5) return -1;
    int minutes = 0;
    for (size_t at = first; at <= last; ++at) {
        if (text[at] < '0' || text[at] > '9') return -1;
        minutes = minutes * 10 + (text[at] - '0');
    }
    return minutes;
}

/// What `mine` has of services, whole also when the host of an older version says nothing of them.
Json ServicesOf(const Json& mine) {
    Json services = {{"all", Json::array()}, {"people", Json::array()}, {"now", Json::array()}};
    services.update(mine.value("services", Json::object()));
    return services;
}

} // namespace

std::string TeamLending::Sign() const {
    std::string sign = m_past ? "past " + m_past->pc + std::to_string(m_past->lines.size()) + (m_past->showsAll ? "all" : "") : m_form ? "form " + m_form->person + std::to_string(m_form->gets) : "list";
    sign += m_known->problem + (m_known->mine.value("hasScript", false) ? " lends" : " no script");
    for (const Json& person : m_known->mine.value("people", Json::array())) sign += person["person"].get<std::string>() + " ";
    for (const Json& each : m_known->mine.value("now", Json::array())) sign += each["id"].get<std::string>() + each["state"].get<std::string>() + " ";
    for (const Json& other : m_known->others) sign += other["id"].get<std::string>() + (other.value("isOn", false) ? "+ " : "- ");
    for (const Json& each : m_known->asked) sign += each["id"].get<std::string>() + " ";
    return sign + services.Sign(ServicesOf(m_known->mine), m_known->services);
}

Json TeamLending::State() const { return {{"isListed", m_known->isKnown}, {"form", m_form ? Json(m_form->person) : Json()}, {"past", m_past ? Json(m_past->isKnown || !m_past->problem.empty() ? "known" : "asked") : Json()}, {"services", services.State()}}; }

// ─── What the host says ─────────────────────────────────────────────────────

void TeamLending::Update(App& app) {
    if (app.team.Board().value("state", "") != "member") {
        if (m_known->isKnown) m_known = std::make_shared<Known>();
        m_form.reset(), m_past.reset(), services.Close();
        return;
    }
    if (m_drawnIn < ImGui::GetFrameCount() - 1) return;
    const auto ask = [&](const auto& known, double seconds, auto&& now) {
        if (known.isAsking) return;
        if (const double due = known.at ? known.at + seconds : 0; ImGui::GetTime() >= due) now();
        else app.host.WakeIn(due - ImGui::GetTime());
    };
    ask(*m_known, kSeen, [&] { Ask(app); });
    if (m_past) ask(*m_past, kPastSeen, [&] { AskPast(app); });
    services.Update(app);
}

void TeamLending::Ask(App& app) {
    m_known->isAsking = true;
    app.link.Ask("team.lending", Json::object(), [known = std::weak_ptr(m_known), &host = app.host](const Json& answer, const std::string& problem) {
        const auto now = known.lock();
        if (!now) return;
        now->isAsking = false, now->at = ImGui::GetTime(), now->problem = problem;
        host.Wake();
        if (!problem.empty() || !answer.is_object()) return;
        now->isKnown = true;
        now->mine = answer.value("mine", Json::object()), now->others = answer.value("others", Json::array()), now->asked = answer.value("asked", Json::array()), now->services = answer.value("services", Json::array());
    });
}

void TeamLending::AskPast(App& app) {
    m_past->isAsking = true;
    app.link.Ask("team.lend-uses", m_past->pc.empty() ? Json::object() : Json{{"pc", m_past->pc}}, [past = std::weak_ptr(m_past), &host = app.host](const Json& answer, const std::string& problem) {
        const auto now = past.lock();
        if (!now) return;
        now->isAsking = false, now->at = ImGui::GetTime(), now->problem = problem;
        host.Wake();
        if (!problem.empty() || !answer.is_object()) return;
        now->isKnown = true, now->lines = answer.value("lines", Json::array()), now->sums = answer.value("sums", Json::array());
    });
}

std::function<void(const Json&)> TeamLending::AfterPress() {
    return [this](const Json&) { m_known->at = 0; };
}

void TeamLending::OpenPast(const std::string& pc, const std::string& name) { m_past = std::make_shared<Past>(), m_past->pc = pc, m_past->name = name; }

// ─── What this PC lends ─────────────────────────────────────────────────────

void TeamLending::DrawForm(App& app, double most) {
    const int least = std::max(1, static_cast<int>(Up(most)));
    ChoiceField("Gets", m_form->gets, {"Minutes of the card", "Nothing"});
    int day = 0, week = 0;
    std::string wrong;
    if (m_form->gets == 0) {
        TextField("Each day", "60", m_form->day, "Minutes of the graphics card from midnight to midnight");
        TextField("Each week", "180", m_form->week, "Minutes of the graphics card from Monday to Sunday");
        day = MinutesIn(m_form->day), week = MinutesIn(m_form->week);
        if (day < 0 || week < 0) wrong = "Type whole minutes, such as 60.";
        else if (day > kMostDay || week > kMostWeek) wrong = std::format("A day has {} minutes, and a week {}.", kMostDay, kMostWeek);
        else if (week < day) wrong = "A week needs at least the minutes of a day.";
        Line(std::format("One run can take {}, so a day needs at least that.", MinutesText(least)), day >= 0 && day < least ? color::kGold : color::kMuted);
        if (!wrong.empty()) Line(wrong, color::kGold);
    } else {
        Line("What waits for them is refused. A model on the card now is finished.", color::kMuted);
    }
    ImGui::BeginDisabled(!wrong.empty() || (m_form->gets == 0 && day < least));
    const bool isSaved = TextButton(icon::kCheck, "Save", true);
    ImGui::EndDisabled();
    StayInRow(icon::kX, "Cancel");
    if (TextButton(icon::kX, "Cancel")) return m_form.reset();
    if (isSaved) app.team.Press(app, "team.lend", {{"person", m_form->person}, {"day", day}, {"week", week}}, [this](const Json&) { m_form.reset(), m_known->at = 0; });
}

void TeamLending::DrawPerson(const App& app, const Json& person, double most) {
    const double day = person.value("day", 0.0), week = person.value("week", 0.0);
    const std::string id = person["person"];
    const std::string text = day <= 0 ? "Gets nothing" : std::format("{} of {} minutes today, {} of {} this week", Up(person.value("usedDay", 0.0)), Up(day), Up(person.value("usedWeek", 0.0)), Up(week));
    if (!Row(person.value("name", "") + (IsMe(app, id) ? " (your other PCs)" : ""), text, color::kMuted, icon::kPencil, "Change...")) return;
    const int first = std::max(day > 0 ? static_cast<int>(Up(day)) : kDay, static_cast<int>(Up(most)));
    m_form = Form{.person = id, .day = std::to_string(first), .week = std::to_string(std::max(week > 0 ? static_cast<int>(Up(week)) : kWeek, first))};
}

void TeamLending::DrawNow(App& app, const Json& now) {
    Heading("On this card for others");
    bool isEmpty = true;
    for (const Json& each : now) {
        const std::string state = each.value("state", ""), name = each.value("name", "");
        if (state != "runs" && state != "waits" && state != "brings") continue; // it ended, and only its PC did not take it yet
        isEmpty = false;
        const size_t before = each.value("before", size_t{0});
        const std::string text = state == "runs" ? std::format("On the card since {}", WhenText(each.value("began", int64_t{0}))) : state == "brings" ? "Its pictures are on their way here" : before ? std::format("Waits since {}, {} before it", WhenText(each.value("asked", int64_t{0})), before) : std::format("Waits since {}, and is the next one", WhenText(each.value("asked", int64_t{0})));
        ImGui::PushID(each["id"].get<std::string>().c_str());
        if (Row(std::format("{}, on {}", name, each.value("pc", "")), text, state == "runs" ? color::kBlue : color::kMuted, icon::kSquare, "Stop..."))
            app.team.Ask({"Stop the model of " + name + "?", state == "runs" ? "They get no model. The minutes that it was on the card count." : "They get no model.", icon::kSquare, "Stop it", "team.lend-stop", {{"id", each["id"]}}, AfterPress()});
        ImGui::PopID();
    }
    if (isEmpty) Line("Nothing now.", color::kMuted);
}

void TeamLending::DrawMine(App& app, const Json& mine) {
    if (!mine.value("hasScript", false)) {
        Line("This PC has no 3D script, so it lends nothing. You name one in AI Services, at \"Your own 3D script\".", color::kMuted);
        if (TextButton(icon::kSparkles, "AI Services")) app.OpenDocument(kServicesDocument);
        return;
    }
    const double most = mine.value("most", 0.0);
    const Json people = mine.value("people", Json::array());
    Line("Who may make 3D models with your script on the card of this PC. Your own work comes first.", color::kMuted);
    if (people.empty()) Line("Nobody else is in the team yet.", color::kMuted);
    for (const Json& person : people) {
        ImGui::PushID(person["person"].get<std::string>().c_str());
        if (m_form && m_form->person == person["person"].get<std::string>()) Line(person.value("name", ""), color::kText), DrawForm(app, most);
        else DrawPerson(app, person, most);
        ImGui::PopID();
    }
    ImGui::Spacing();
    bool isOnlyAway = mine.value("onlyAway", true);
    if (Checkbox("Only while I am away", &isOnlyAway)) app.team.Press(app, "team.lend-away", {{"on", isOnlyAway}}, AfterPress());
    shown.emplace_back("Only while I am away");
    Line("A model for others begins after 10 minutes without mouse and keyboard.", color::kMuted);
    DrawNow(app, mine.value("now", Json::array()));
    ImGui::Spacing();
    if (TextButton(icon::kHistory, "History...")) OpenPast("", "");
}

// ─── What others lend to this PC ────────────────────────────────────────────

void TeamLending::DrawOthers(const Json& others) {
    Heading("Lent to you");
    Line("The PC that makes a model sees the words and pictures you send. It keeps when and how long, not what.", color::kMuted);
    for (const Json& other : others) {
        const std::string id = other["id"], pc = other.value("pc", "");
        const auto left = [&](const char* field) { return std::max(0.0, std::floor(other[field][1].get<double>() - other[field][0].get<double>())); };
        const double week = left("week"), day = std::min(left("day"), week), most = other.value("most", 0.0);
        const size_t before = other.value("before", size_t{0});
        const bool isOn = other.value("isOn", false), isEnough = day >= most;
        const std::string state = !isOn ? "Off" : !isEnough ? std::format("Too little for a run, which can take {}", MinutesText(most)) : other.value("forAway", false) ? "Waits until the person there is away" : before ? std::format("{} before you", before) : "Free";
        ImGui::PushID(id.c_str());
        if (Row(std::format("{}, of {}", pc, other.value("name", "")), std::format("{:.0f} minutes left today, {:.0f} this week. {}", day, week, state), !isOn ? color::kFaint : !isEnough ? color::kGold : color::kMuted, icon::kHistory, "History...", isOn)) OpenPast(id, pc);
        ImGui::PopID();
    }
}

void TeamLending::DrawAsked(App& app, const Json& asked) {
    Heading("You asked for");
    for (const Json& each : asked) {
        ImGui::PushID(each["id"].get<std::string>().c_str());
        if (Row("A 3D model, at " + WhenText(each.value("asked", int64_t{0})), each.value("progress", ""), color::kBlue, icon::kSquare, "Stop..."))
            app.team.Ask({"Stop this 3D model?", "You get no model. The minutes that it was on the card of " + each.value("pc", "") + " count.", icon::kSquare, "Stop it", "team.lend-cancel", {{"id", each["id"]}}, AfterPress()});
        ImGui::PopID();
    }
}

// ─── The history ────────────────────────────────────────────────────────────

void TeamLending::DrawSums(const Json& sums) {
    if (sums.empty() || !ImGui::BeginTable("##sums", 4, ImGuiTableFlags_BordersInnerH)) return;
    ImGui::TableSetupColumn("Minutes", ImGuiTableColumnFlags_WidthStretch);
    for (const char* name : {"Today", "Week", "Month"}) ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthFixed, Px(56));
    ImGui::TableNextRow();
    for (const char* name : {"Minutes of the card", "Today", "Week", "Month"}) ImGui::TableNextColumn(), Line(name, color::kMuted);
    for (const Json& sum : sums) {
        ImGui::TableNextRow(), ImGui::TableNextColumn();
        Line(sum.value("name", ""), color::kText);
        for (const char* field : {"day", "week", "month"}) ImGui::TableNextColumn(), Line(std::to_string(Up(sum.value(field, 0.0))), color::kText);
    }
    ImGui::EndTable();
    ImGui::Spacing();
}

void TeamLending::DrawLines(const Past& past) {
    const bool isMine = past.pc.empty(), isWide = ImGui::GetContentRegionAvail().x >= Px(kTable);
    if (!ImGui::BeginTable("##lines", isWide ? 4 : 1, ImGuiTableFlags_BordersInnerH)) return;
    if (isWide) {
        ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, Px(120));
        ImGui::TableSetupColumn("Who", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Minutes", ImGuiTableColumnFlags_WidthFixed, Px(105));
        ImGui::TableSetupColumn("End", ImGuiTableColumnFlags_WidthFixed, Px(130));
    } else {
        ImGui::TableSetupColumn("All", ImGuiTableColumnFlags_WidthStretch); // by itself it would be as wide as one letter
    }
    const size_t count = past.showsAll ? past.lines.size() : std::min(kFirstLines, past.lines.size());
    for (size_t i = 0; i < count; ++i) {
        const Json& line = past.lines[i];
        const std::string when = WhenText(line.value("time", int64_t{0})), who = std::format("{}, on {}", line.value("name", ""), line.value("pc", "")), end = EndText(line.value("end", ""), isMine);
        // A model that was made was on the card, also when it was too short there to count.
        const std::string minutes = end == "made" && line.value("minutes", 0.0) <= 0 ? "under a minute" : MinutesText(line.value("minutes", 0.0));
        ImGui::TableNextRow(), ImGui::TableNextColumn();
        if (!isWide) {
            Line(who, color::kText), Line(std::format("{}: {}, {}", when, minutes, end), color::kMuted);
            continue;
        }
        Line(when, color::kMuted), ImGui::TableNextColumn();
        Line(who, color::kText), ImGui::TableNextColumn();
        Line(minutes, color::kText), ImGui::TableNextColumn();
        Line(end, end == "made" ? color::kGreen : color::kMuted);
    }
    ImGui::EndTable();
}

void TeamLending::DrawPast() {
    const auto past = m_past; // a press closes it
    Line(past->pc.empty() ? "What others made on the card of this PC. It keeps when and how long, not what." : "On " + past->name + ". It keeps when and how long, not what.", color::kMuted);
    if (TextButton(icon::kArrowLeft, "Back")) m_past.reset();
    ImGui::Spacing();
    if (!past->problem.empty()) Line(past->problem, color::kGold);
    if (!past->isKnown) {
        if (past->problem.empty()) Line(past->pc.empty() ? "Asking the host..." : "Asking " + past->name + "...", color::kMuted);
        return;
    }
    if (past->lines.empty()) Line("Nothing is over yet. A line comes here when a model is made or given up.", color::kMuted);
    DrawSums(past->sums);
    DrawLines(*past);
    if (!past->showsAll && past->lines.size() > kFirstLines && TextButton(icon::kChevronDown, std::format("Show all {}", past->lines.size()).c_str())) past->showsAll = true;
}

void TeamLending::DrawServices(App& app) {
    services.shown.clear();
    const auto known = m_known; // a press changes it
    if (!known->isKnown) return known->problem.empty() ? services.Say("Asking the host...") : void();
    services.Draw(app, ServicesOf(known->mine), known->services, known->mine.value("people", Json::array()), [this] { m_known->at = 0; });
}

void TeamLending::Draw(App& app) {
    shown.clear(), m_drawnIn = ImGui::GetFrameCount();
    if (m_past) return DrawPast();
    const Json mine = m_known->mine, others = m_known->others, asked = m_known->asked; // a press changes them
    if (!m_known->problem.empty()) Line(m_known->problem, color::kGold);
    if (!m_known->isKnown) return m_known->problem.empty() ? Line("Asking the host...", color::kMuted) : void();
    if (m_form && std::ranges::none_of(mine.value("people", Json::array()), [&](const Json& each) { return each["person"].get<std::string>() == m_form->person; })) m_form.reset();
    DrawMine(app, mine);
    if (!others.empty()) DrawOthers(others);
    if (!asked.empty()) DrawAsked(app, asked);
}

} // namespace next
