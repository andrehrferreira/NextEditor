#include "team_page/lent_services.h"
#include "app/app.h"
#include "platform/host.h"
#include "services_page/services_page.h"
#include "team_page/page_parts.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <set>

namespace next {
namespace {

/// Seconds between two questions for a history while somebody looks, and until a button that just came may be pressed.
constexpr double kPastSeen = 10, kMayBePressed = 0.7;
/// The most that the host takes as a limit.
constexpr int64_t kMostOfService = 1'000'000'000;
/// Narrower than this what was used stands under the name of the service.
constexpr float kBeside = 500;
constexpr float kService = 120, kUsed = 150, kCost = 80, kEnd = 120, kSum = 80;

/// "1,234,567", up to the next whole one, so that what is left is never said too large.
std::string CountText(double count) {
    std::string text = std::to_string(static_cast<int64_t>(std::ceil(std::max(0.0, count))));
    for (size_t at = text.size(); at > 3; at -= 3) text.insert(at - 3, ",");
    return text;
}

/// "1 picture", "20 pictures".
std::string Counted(double count, const std::string& unit) {
    std::string number = CountText(count);
    if (unit.empty()) return number; // a service that this PC does not know any more
    return number + " " + (number == "1" && unit.ends_with('s') ? unit.substr(0, unit.size() - 1) : unit);
}

/// A whole number that somebody typed, -1 when it is something else. "1,500" is not taken, because for some people it is one and a half.
int64_t NumberIn(const std::string& text) {
    const size_t first = text.find_first_not_of(' '), last = text.find_last_not_of(' ');
    if (first == std::string::npos || last - first > 10) return -1;
    int64_t number = 0;
    for (size_t at = first; at <= last; ++at) {
        if (text[at] < '0' || text[at] > '9') return -1;
        number = number * 10 + (text[at] - '0');
    }
    return number;
}

/// The one of this kind, or nothing when this PC does not know it any more.
Json Of(const Json& kinds, const std::string& kind) {
    const auto found = std::ranges::find_if(kinds, [&](const Json& each) { return each["kind"] == kind; });
    return found == kinds.end() ? Json::object() : *found;
}

/// "OpenAI", or its number when this PC does not know it any more.
std::string NameOf(const Json& kinds, const std::string& kind) {
    const Json thing = Of(kinds, kind);
    return thing.value("name", kind.substr(0, kind.find(':')));
}

/// With what it makes, because one service can make two things: "ElevenLabs, sounds".
std::string LongName(const Json& kinds, const std::string& kind) {
    const std::string unit = Of(kinds, kind).value("unit", "");
    return NameOf(kinds, kind) + (unit.empty() ? "" : ", " + unit);
}

bool IsLent(const Json& right) { return right.value("day", 0.0) > 0; }

/// "12 of 20 pictures today, 40 of 60 this week".
std::string UseText(double usedDay, double day, double usedWeek, double week, const std::string& unit) {
    return std::format("{} of {} today, {} of {} this week", CountText(usedDay), Counted(day, unit), CountText(usedWeek), CountText(week));
}

/// For the hint, because in the line it could make another line, and all under it would move.
const char* UsedUpText(double usedDay, double day, double usedWeek, double week) { return usedWeek >= week ? "Used up until Monday" : usedDay >= day ? "Used up until midnight" : ""; }

} // namespace

std::string LentServices::Sign(const Json& mine, const Json& theirs) const {
    std::string sign = m_past ? "past " + m_past->pc + m_past->person + std::to_string(m_past->lines.size()) + (m_past->showsAll ? "all" : "") : m_form ? "form " + m_form->person + m_form->kind : "list";
    for (const Json& right : mine.value("people", Json::array())) sign += right["person"].get<std::string>() + right["kind"].get<std::string>() + " ";
    for (const Json& each : theirs) sign += each["id"].get<std::string>() + each["kind"].get<std::string>() + (each.value("isOn", false) ? "+ " : "- ");
    // What runs comes and goes all the time, so only how many lines there are counts, and its own buttons wait by themselves.
    if (!m_past && !m_form) sign += std::to_string(std::max<size_t>(1, mine.value("now", Json::array()).size()));
    return sign;
}

Json LentServices::State() const { return {{"form", m_form ? Json(m_form->person + " " + m_form->kind) : Json()}, {"past", m_past ? Json(m_past->isKnown || !m_past->problem.empty() ? "known" : "asked") : Json()}}; }

// ─── The history that is open ───────────────────────────────────────────────

void LentServices::Update(App& app) {
    if (!m_past || m_past->isAsking) return;
    if (const double due = m_past->at ? m_past->at + kPastSeen : 0; ImGui::GetTime() >= due) AskPast(app);
    else app.host.WakeIn(due - ImGui::GetTime());
}

void LentServices::AskPast(App& app) {
    m_past->isAsking = true;
    app.link.Ask("team.lend-uses", m_past->pc.empty() ? Json::object() : Json{{"pc", m_past->pc}}, [past = std::weak_ptr(m_past), &host = app.host](const Json& answer, const std::string& problem) {
        const auto now = past.lock();
        if (!now) return;
        now->isAsking = false, now->at = ImGui::GetTime(), now->problem = problem;
        host.Wake();
        if (!problem.empty() || !answer.is_object()) return;
        const Json services = answer.value("services", Json::object());
        now->isKnown = true, now->lines = services.value("lines", Json::array()), now->sums = services.value("sums", Json::array());
    });
}

void LentServices::OpenPast(const std::string& pc, const std::string& name) { m_past = std::make_shared<Past>(), m_past->pc = pc, m_past->name = name; }

// ─── Parts ──────────────────────────────────────────────────────────────────

bool LentServices::Header(const std::string& name, const char* image, const char* button, bool isOn) {
    const FieldRow field;
    const float from = ImGui::GetCursorPosX(), right = TextButtonWidth(image, button), left = ImGui::GetContentRegionAvail().x - right;
    AlignToButton();
    ImGui::PushTextWrapPos(from + left - Px(metric::kMargin));
    Line(name, color::kText);
    ImGui::PopTextWrapPos();
    ImGui::SameLine(from + left);
    ImGui::BeginDisabled(!isOn);
    const bool isPressed = TextButton(image, button);
    ImGui::EndDisabled();
    return isPressed;
}

bool LentServices::Service(const std::string& name, const std::string& text, ImU32 tint, const std::string& hint, const char* usedUp) {
    bool isPressed = false;
    const bool isWide = ImGui::GetContentRegionAvail().x >= Px(kBeside);
    if (!ImGui::BeginTable("##service", isWide ? 3 : 2)) return false;
    if (isWide) ImGui::TableSetupColumn("Service", ImGuiTableColumnFlags_WidthFixed, Px(kService));
    ImGui::TableSetupColumn("Used", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Change", ImGuiTableColumnFlags_WidthFixed, Px(metric::kAction));
    ImGui::TableNextRow(), ImGui::TableNextColumn();
    if (isWide) ImGui::AlignTextToFramePadding();
    Line(name, color::kMuted);
    if (isWide) ImGui::TableNextColumn(), ImGui::AlignTextToFramePadding();
    Line(text, tint);
    if (*usedUp) Tooltip(usedUp);
    ImGui::TableNextColumn();
    if (!hint.empty()) isPressed = IconButton("change", icon::kPencil, hint.c_str());
    ImGui::EndTable();
    return isPressed;
}

// ─── What this PC lends ─────────────────────────────────────────────────────

void LentServices::DrawForm(App& app, const Json& all, const Json& rights, const std::function<void()>& changed) {
    const auto begin = [&](const std::string& kind) {
        const Json thing = Of(all, kind);
        m_form->kind = kind, m_form->day = std::format("{:.0f}", thing.value("beginDay", 0.0)), m_form->week = std::format("{:.0f}", thing.value("beginWeek", 0.0));
    };
    if (m_form->isNew) {
        std::vector<std::string> kinds, names;
        for (const Json& each : all) {
            const std::string kind = each["kind"];
            if (std::ranges::any_of(rights, [&](const Json& right) { return right["person"] == m_form->person && right["kind"] == kind && IsLent(right); })) continue;
            kinds.push_back(kind), names.push_back(LongName(all, kind) + (each.value("isReady", false) ? "" : " (not ready)"));
        }
        if (kinds.empty()) return m_form.reset();
        if (!std::ranges::contains(kinds, m_form->kind)) {
            const auto ready = std::ranges::find_if(kinds, [&](const std::string& kind) { return Of(all, kind).value("isReady", false); });
            begin(ready == kinds.end() ? kinds.front() : *ready);
        }
        std::vector<const char*> words;
        for (const std::string& name : names) words.push_back(name.c_str());
        int chosen = static_cast<int>(std::ranges::find(kinds, m_form->kind) - kinds.begin());
        const int before = chosen;
        ChoiceField("Service", chosen, words);
        if (chosen != before) begin(kinds[static_cast<size_t>(chosen)]);
    } else {
        Line(LongName(all, m_form->kind), color::kText);
    }
    const Json thing = Of(all, m_form->kind);
    const std::string unit = thing.value("unit", "");
    if (!thing.value("isReady", false)) Line("It gives nothing now: " + thing.value("why", ""), color::kGold);
    TextField("Each day", "20", m_form->day, "From midnight to midnight");
    TextField("Each week", "60", m_form->week, "From Monday to Sunday");
    const int64_t day = NumberIn(m_form->day), week = NumberIn(m_form->week);
    const std::string wrong = day < 0 || week < 0 ? "Type whole numbers without a comma, such as 1500." : day == 0 ? "A day needs at least 1." : week < day ? "A week needs at least as much as a day." : week > kMostOfService ? "A week has at most " + CountText(static_cast<double>(kMostOfService)) + "." : "";
    Line(wrong.empty() ? std::format("At most {} a day and {} a week, which you pay.", Counted(static_cast<double>(day), unit), CountText(static_cast<double>(week))) : wrong, wrong.empty() ? color::kMuted : color::kGold);
    const auto press = [&](int64_t newDay, int64_t newWeek) { app.team.Press(app, "team.lend", {{"person", m_form->person}, {"kind", m_form->kind}, {"day", newDay}, {"week", newWeek}}, [this, changed](const Json&) { m_form.reset(), changed(); }); };
    ImGui::BeginDisabled(!wrong.empty());
    if (TextButton(icon::kCheck, m_form->isNew ? "Lend" : "Save", true)) press(day, week);
    ImGui::EndDisabled();
    if (!m_form->isNew) {
        StayInRow(icon::kX, "Stop lending");
        if (TextButton(icon::kX, "Stop lending")) press(0, 0);
    }
    StayInRow(icon::kArrowLeft, "Cancel");
    if (TextButton(icon::kArrowLeft, "Cancel")) m_form.reset();
}

void LentServices::DrawPerson(App& app, const Json& person, const Json& mine, const std::function<void()>& changed) {
    const std::string id = person["person"];
    const Json &all = mine["all"], &rights = mine["people"];
    const auto isTheirs = [&](const Json& right) { return right["person"] == id; };
    const bool isOpen = m_form && m_form->person == id, hasAll = std::ranges::count_if(rights, [&](const Json& right) { return isTheirs(right) && IsLent(right); }) >= std::ssize(all);
    if (Header(person.value("name", "") + (IsMe(app, id) ? " (your other PCs)" : ""), icon::kPlus, "Lend...", !hasAll)) m_form = Form{.person = id, .kind = "", .day = "", .week = "", .isNew = true};
    ImGui::Indent(Px(metric::kWideMargin));
    if (std::ranges::none_of(rights, isTheirs) && !isOpen) Line("Gets nothing", color::kMuted);
    for (const Json& right : rights) {
        if (!isTheirs(right)) continue;
        const std::string kind = right["kind"], unit = Of(all, kind).value("unit", "");
        const double day = right["day"], week = right["week"], usedDay = right["usedDay"], usedWeek = right["usedWeek"];
        ImGui::PushID(kind.c_str());
        if (isOpen && !m_form->isNew && m_form->kind == kind) {
            DrawForm(app, all, rights, changed);
        } else if (!IsLent(right)) {
            Service(NameOf(all, kind), std::format("{} today, {} this week. Not lent any more", Counted(usedDay, unit), CountText(usedWeek)), color::kFaint, "", "");
        } else if (Service(NameOf(all, kind), UseText(usedDay, day, usedWeek, week, unit), usedDay >= day || usedWeek >= week ? color::kGold : color::kText, "Change what they get of " + LongName(all, kind), UsedUpText(usedDay, day, usedWeek, week))) {
            m_form = Form{.person = id, .kind = kind, .day = std::format("{:.0f}", day), .week = std::format("{:.0f}", week)};
        }
        ImGui::PopID();
    }
    if (isOpen && m_form && m_form->isNew) DrawForm(app, all, rights, changed);
    ImGui::Unindent(Px(metric::kWideMargin));
    ImGui::Spacing();
}

void LentServices::DrawMine(App& app, const Json& mine, const Json& people, const std::function<void()>& changed) {
    const Json &all = mine["all"], &rights = mine["people"];
    if (rights.empty() && std::ranges::none_of(all, [](const Json& each) { return each.value("isReady", false); })) {
        Line("None of your AI services with a key is ready, so there is nothing to lend.", color::kMuted);
        if (TextButton(icon::kSparkles, "AI Services")) app.OpenDocument(kServicesDocument);
        return;
    }
    Line("How much each person may use of your AI services. The keys stay on this PC.", color::kMuted);
    if (people.empty()) Line("Nobody else is in the team yet.", color::kMuted);
    std::set<std::string> said; // once for each service, and not at each person
    for (const Json& right : rights) {
        const std::string kind = right["kind"];
        const Json thing = Of(all, kind);
        if (!IsLent(right) || thing.value("isReady", false) || !said.insert(kind).second) continue;
        Line(std::format("{} gives nothing now: {}", LongName(all, kind), thing.value("why", "")), color::kGold);
    }
    ImGui::Spacing();
    for (const Json& person : people) {
        ImGui::PushID(person["person"].get<std::string>().c_str());
        DrawPerson(app, person, mine, changed);
        ImGui::PopID();
    }
    ImGui::Spacing();
    if (TextButton(icon::kHistory, "History...")) OpenPast("", "");
    if (!m_form) DrawNow(app, mine, changed); // it would move and take the keys while somebody types
}

void LentServices::DrawNow(App& app, const Json& mine, const std::function<void()>& changed) {
    const FieldRow field;
    Heading("Asked of your services now");
    Json now = Json::array();
    std::string ids;
    for (const Json& each : mine["now"])
        if (const std::string state = each.value("state", ""); state == "runs" || state == "waits") now.push_back(each), ids += each["id"].get<std::string>() + " ";
    if (ids != m_now) m_now = ids, m_nowAt = ImGui::GetTime();
    const bool isNew = ImGui::GetTime() - m_nowAt < kMayBePressed;
    if (isNew) app.host.Wake();
    if (now.empty()) AlignToButton(), Line("Nothing now.", color::kMuted);
    for (const Json& each : now) {
        const std::string kind = each["kind"], name = each.value("name", ""), service = NameOf(mine["all"], kind), unit = Of(mine["all"], kind).value("unit", "");
        const bool isWaiting = each["state"] == "waits";
        ImGui::PushID(each["id"].get<std::string>().c_str());
        const float from = ImGui::GetCursorPosX(), left = ImGui::GetContentRegionAvail().x - TextButtonWidth(icon::kSquare, "Stop...");
        AlignToButton();
        ImGui::PushTextWrapPos(from + left - Px(metric::kMargin));
        Line(std::format("{}, on {}: {}, {}{}, {} {}", name, each.value("pc", ""), service, unit == "tokens" ? "up to " : "", Counted(each.value("most", 0.0), unit), isWaiting ? "waits since" : "since", WhenText(isWaiting ? each.value("asked", int64_t{0}) : each.value("began", int64_t{0}))), color::kText);
        ImGui::PopTextWrapPos();
        ImGui::SameLine(from + left);
        ImGui::BeginDisabled(isNew);
        if (TextButton(icon::kSquare, "Stop..."))
            app.team.Ask({"Stop what " + name + " asked for?", isWaiting ? "They get nothing." : "They get nothing. What " + service + " began can cost you all the same, so it counts.", icon::kSquare, "Stop it", "team.lend-stop", {{"id", each["id"]}}, [changed](const Json&) { changed(); }});
        ImGui::EndDisabled();
        ImGui::PopID();
    }
}

// ─── What others lend to this PC ────────────────────────────────────────────

void LentServices::DrawTheirs(const Json& theirs) {
    Heading("Lent to you");
    Line("Their PC sees what you ask for. It writes down that you asked, and not what.", color::kMuted);
    std::set<std::string> pcs;
    for (const Json& first : theirs) {
        const std::string id = first["id"], pc = first.value("pc", "");
        if (!pcs.insert(id).second) continue;
        const bool isOn = first.value("isOn", false);
        ImGui::PushID(id.c_str());
        if (Header(std::format("{}, on {}{}", first.value("name", ""), pc, isOn ? "" : " (off)"), icon::kHistory, "History...", isOn)) OpenPast(id, pc);
        ImGui::Indent(Px(metric::kWideMargin));
        for (const Json& each : theirs) {
            if (each["id"] != id) continue;
            const double usedDay = each["day"][0], day = each["day"][1], usedWeek = each["week"][0], week = each["week"][1];
            const bool isUsedUp = usedDay >= day || usedWeek >= week, isReady = each.value("isReady", false);
            const std::string why = isOn && !isReady && !isUsedUp ? ". " + each.value("why", "") : "";
            ImGui::PushID(each["kind"].get<std::string>().c_str());
            Service(each.value("serviceName", ""), UseText(usedDay, day, usedWeek, week, each.value("unit", "")) + why, !isOn ? color::kFaint : isUsedUp || !isReady ? color::kGold : color::kText, "", UsedUpText(usedDay, day, usedWeek, week));
            ImGui::PopID();
        }
        ImGui::Unindent(Px(metric::kWideMargin));
        ImGui::PopID();
    }
}

// ─── The history ────────────────────────────────────────────────────────────

void LentServices::DrawSums(const Json& kinds) {
    if (m_past->sums.empty() || !ImGui::BeginTable("##sums", 4, ImGuiTableFlags_BordersInnerH)) return;
    ImGui::TableSetupColumn("Used", ImGuiTableColumnFlags_WidthStretch);
    for (const char* name : {"Today", "Week", "Month"}) ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthFixed, Px(kSum));
    ImGui::TableNextRow();
    for (const char* name : {"Used", "Today", "Week", "Month"}) ImGui::TableNextColumn(), Line(name, color::kMuted);
    std::set<std::string> people;
    for (const Json& first : m_past->sums) {
        const std::string person = first["person"];
        if ((!m_past->person.empty() && person != m_past->person) || !people.insert(person).second) continue;
        ImGui::TableNextRow(), ImGui::TableNextColumn();
        PushText(GetFonts().bold, metric::kText), Line(first.value("name", ""), color::kText), ImGui::PopFont();
        for (const Json& sum : m_past->sums) {
            if (sum["person"] != person) continue;
            ImGui::TableNextRow(), ImGui::TableNextColumn();
            ImGui::Indent(Px(metric::kWideMargin)), Line(LongName(kinds, sum["kind"]), color::kText), ImGui::Unindent(Px(metric::kWideMargin));
            for (const char* field : {"day", "week", "month"}) ImGui::TableNextColumn(), Line(CountText(sum.value(field, 0.0)), sum.value(field, 0.0) > 0 ? color::kText : color::kFaint);
        }
    }
    ImGui::EndTable();
    ImGui::Spacing();
}

void LentServices::DrawLines(const Json& kinds) {
    Json lines = Json::array();
    for (const Json& line : m_past->lines)
        if (m_past->person.empty() || line["person"] == m_past->person) lines.push_back(line);
    const bool isMine = m_past->pc.empty(), isWide = ImGui::GetContentRegionAvail().x >= Px(kTable);
    if (!ImGui::BeginTable("##lines", isWide ? 6 : 1, ImGuiTableFlags_BordersInnerH)) return;
    if (isWide) {
        ImGui::TableSetupColumn("When", ImGuiTableColumnFlags_WidthFixed, Px(kService));
        for (const char* name : {"Who", "What"}) ImGui::TableSetupColumn(name, ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Used", ImGuiTableColumnFlags_WidthFixed, Px(kUsed));
        ImGui::TableSetupColumn("Cost", ImGuiTableColumnFlags_WidthFixed, Px(kCost));
        ImGui::TableSetupColumn("End", ImGuiTableColumnFlags_WidthFixed, Px(kEnd));
    } else {
        ImGui::TableSetupColumn("All", ImGuiTableColumnFlags_WidthStretch); // by itself it would be as wide as one letter
    }
    const size_t count = m_past->showsAll ? lines.size() : std::min(kFirstLines, lines.size());
    for (size_t i = 0; i < count; ++i) {
        const Json &line = lines[i], more = line.value("more", Json::object());
        const std::string kind = line["kind"], model = more.value("model", ""), cost = more.value("cost", ""), end = EndText(line.value("end", ""), isMine);
        const std::string when = WhenText(line.value("time", int64_t{0})), who = std::format("{}, on {}", line.value("name", ""), line.value("pc", "")), what = NameOf(kinds, kind) + (model.empty() ? "" : ", " + model);
        const double in = more.value("tokensIn", 0.0), out = more.value("tokensOut", 0.0);
        const std::string unit = Of(kinds, kind).value("unit", ""), tokens = in + out > 0 ? std::format("{} tokens in, {} out", CountText(in), CountText(out)) : "";
        // Of an answer the tokens are what counts, so they are not said twice.
        const std::string used = unit == "tokens" && !tokens.empty() ? tokens : Counted(line.value("minutes", 0.0), unit) + (tokens.empty() ? "" : ", " + tokens);
        ImGui::TableNextRow(), ImGui::TableNextColumn();
        if (!isWide) {
            Line(who, color::kText), Line(std::format("{}: {}, {}, {}{}", when, what, used, cost.empty() ? "" : cost + ", ", end), color::kMuted);
            continue;
        }
        Line(when, color::kMuted), ImGui::TableNextColumn();
        Line(who, color::kText), ImGui::TableNextColumn();
        Line(what, color::kText), ImGui::TableNextColumn();
        Line(used, color::kText), ImGui::TableNextColumn();
        Line(cost, color::kText), ImGui::TableNextColumn();
        Line(end, end == "made" ? color::kGreen : color::kMuted);
    }
    ImGui::EndTable();
    if (count < lines.size() && TextButton(icon::kChevronDown, std::format("Show all {}", lines.size()).c_str())) m_past->showsAll = true;
}

void LentServices::DrawPast(const Json& kinds) {
    const auto past = m_past; // a press closes it
    Line(past->pc.empty() ? "What others used of your services: when and how much, not what for." : "On " + past->name + ": when and how much, not what for.", color::kMuted);
    if (TextButton(icon::kArrowLeft, "Back")) return m_past.reset();
    ImGui::Spacing();
    if (!past->problem.empty()) Line(past->problem, color::kGold);
    if (!past->isKnown) {
        if (past->problem.empty()) Line(past->pc.empty() ? "Asking the host..." : "Asking " + past->name + "...", color::kMuted);
        return;
    }
    if (past->lines.empty() && past->sums.empty()) return Line("Nothing is over yet. A line comes here when something is made or given up.", color::kMuted);
    std::vector<std::string> people = {""}, names = {"Everybody"};
    for (const Json& sum : past->sums)
        if (const std::string person = sum["person"]; !std::ranges::contains(people, person)) people.push_back(person), names.push_back(sum.value("name", ""));
    if (people.size() > 2) {
        std::vector<const char*> words;
        for (const std::string& name : names) words.push_back(name.c_str());
        const auto found = std::ranges::find(people, past->person);
        int chosen = found == people.end() ? 0 : static_cast<int>(found - people.begin());
        ChoiceField("Of", chosen, words);
        past->person = people[static_cast<size_t>(chosen)];
        ImGui::Spacing();
    }
    DrawSums(kinds);
    DrawLines(kinds);
}

void LentServices::Draw(App& app, const Json& mine, const Json& theirs, const Json& people, const std::function<void()>& changed) {
    const auto isKnown = [&](const std::string& person) { return std::ranges::any_of(people, [&](const Json& each) { return each["person"] == person; }); };
    if (m_form && (!isKnown(m_form->person) || (!m_form->isNew && Of(mine["all"], m_form->kind).empty()))) m_form.reset();
    if (m_past) {
        Json kinds = mine["all"];
        if (!m_past->pc.empty()) {
            kinds = Json::array();
            for (const Json& each : theirs)
                if (each["id"] == m_past->pc) kinds.push_back({{"kind", each["kind"]}, {"name", each.value("serviceName", "")}, {"unit", each.value("unit", "")}});
        }
        return DrawPast(kinds);
    }
    DrawMine(app, mine, people, changed);
    if (!theirs.empty()) DrawTheirs(theirs);
}

} // namespace next
