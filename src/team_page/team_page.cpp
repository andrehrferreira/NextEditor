#include "team_page/team_page.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "team_page/page_parts.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <ctime>
#include <format>
#include <imgui.h>

namespace next {
namespace {

constexpr float kMostWidth = 860;
/// Columns of a computer, from the left: its name and how it is reached.
constexpr float kPc = 20, kWay = 220;
/// Who knocks comes at any moment, so a click that was meant for something else is no answer.
constexpr double kMayBePressed = 0.7;

struct Look {
    const char* image;
    ImU32 tint;
    std::string text;
};

/// "18:40", with the day when it is not today.
std::string TimeText(int64_t time) {
    const std::time_t seconds = time, now = Now();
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

Look LookOf(const Json& pc) {
    const std::string way = pc["way"];
    if (pc.value("why", "") == "other-version") return {icon::kTriangleAlert, color::kGold, "Needs a newer NextEditor"};
    if (way == "here") return {icon::kCircleCheck, color::kGreen, "This PC"};
    if (way == "direct") return {icon::kCircleCheck, color::kGreen, "Direct"};
    if (way == "relay") return {icon::kCircleCheck, color::kGold, "Through the server, slower"};
    if (way == "calling") return {icon::kLoaderCircle, color::kBlue, "Calling"};
    const int64_t since = pc.value("since", int64_t{0});
    return {icon::kCircle, color::kFaint, since ? "Off since " + TimeText(since) : "Off"};
}

/// The number in two halves, as it is said aloud: 418 205.
std::string Spoken(std::string number) {
    if (number.size() == 6) number.insert(3, " ");
    return number;
}

} // namespace

void TeamPage::Line(const std::string& text, ImU32 tint) {
    m_lines.push_back(text);
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void TeamPage::Title(const char* text) {
    m_lines.emplace_back(text);
    ImGui::Spacing();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void TeamPage::Draw(App& app) {
    app.team.NoteDrawn();
    m_lines.clear();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(24), Px(16)));
    ImGui::BeginChild("##team", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    PushText(nullptr, metric::kTitleText);
    ImGui::TextUnformatted("Team");
    ImGui::PopFont();
    ImGui::BeginChild("##column", {std::min(ImGui::GetContentRegionAvail().x, Px(kMostWidth)), 0}, ImGuiChildFlags_AutoResizeY);
    Line("One network for the PCs of your team, and only for who you let in. It is a part of NextEditor: no other program sees it.", color::kMuted);
    ImGui::Spacing();
    const HostLink::State state = app.link.Now();
    const Json board = app.team.Board(); // an answer may come while it is drawn
    ImGui::BeginDisabled(IsAgentInput() || app.team.isDriven);
    if (!GetSettings().On("host.enabled")) {
        Line("The network runs in a program of its own, one for all the windows, and it is off.", color::kText);
        ImGui::Spacing();
        if (TextButton(icon::kPower, "Turn it on", true)) GetSettings().layers.editor["host.enabled"] = true;
    } else if (state == HostLink::State::Stopped) {
        Line(app.link.Problem(), color::kGold);
        ImGui::Spacing();
        if (TextButton(icon::kRefreshCw, "Start it again", true)) app.link.StartAgain();
    } else if (!board.contains("state")) {
        const std::string& problem = app.team.BoardProblem();
        Line(state == HostLink::State::Off ? "This window has no store, so it has no team" : !problem.empty() ? problem : "Asking the host...", problem.empty() ? color::kMuted : color::kGold);
    } else {
        DrawState(app, board);
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
    ImGui::EndChild();
    m_desk = app.team.State();
}

void TeamPage::DrawState(App& app, const Json& board) {
    const std::string state = board["state"], problem = board.value("problem", "");
    if (state == "off") {
        Line("Not finished: nothing of a project is shared yet. With it on, this PC can be in the network of a team.", color::kText);
        ImGui::Spacing();
        if (TextButton(icon::kPower, "Turn it on", true)) GetSettings().layers.editor["team.enabled"] = true;
        return;
    }
    if (!app.team.HasSecretOpen() && !app.team.Problem().empty() && app.team.Problem() != problem) Line(app.team.Problem(), color::kGold);
    if (!problem.empty()) Line(problem, color::kGold);
    if (!GetSettings().On("remote.enabled")) {
        Line(kTeamNeedsRemote, color::kGold);
        if (TextButton(icon::kPower, "Turn it on")) GetSettings().layers.editor["remote.enabled"] = true;
        ImGui::Spacing();
    }
    if (const Json note = board.value("note", Json()); note.is_object()) DrawNote(app, note);
    if (board["link"] == "stopped") {
        Line(problem.empty() ? "The connection program fell too often." : "The network does not run.", color::kGold);
        if (TextButton(icon::kRefreshCw, "Start it again", true)) app.team.Tell(app, "team.start");
    } else if (board["link"] == "starting" && state == "member") {
        Line("Starting...", color::kMuted);
    }
    ImGui::BeginDisabled(!app.team.MayPress());
    if (state == "none") DrawNone(app);
    else if (state == "making") DrawMaking(app, board);
    else if (state == "entering") Line("Knocking...", color::kText), DrawStop(app, "Stop");
    else if (state == "knocking") DrawKnocking(app, board);
    else if (state == "member") DrawMember(app, board);
    ImGui::EndDisabled();
}

void TeamPage::DrawNote(App& app, const Json& note) {
    const std::string why = note["why"], by = note.value("by", "");
    if (why == "taken-out") Line((by.empty() ? "This PC was taken" : by + " took this PC") + " out of the team. Your files are all still here.", color::kGold);
    else if (why == "no") Line("They did not let this PC in.", color::kGold);
    else if (why == "gone") Line("The code does not count any more. Ask for a new one.", color::kGold);
    else if (why == "cut-off") Line("NextEditor closed in the middle, so this PC is in no network. Do it again.", color::kGold);
    else Line("The network was not made.", color::kGold);
    if (TextButton(icon::kCheck, "OK")) app.team.Tell(app, "team.seen");
    ImGui::Spacing();
}

void TeamPage::DrawNone(App& app) {
    TextField("Your name", "Rui", m_name, "The name that your team sees");
    const bool isNameless = IsEmpty(m_name), isWaiting = app.team.IsWaiting();
    Line(isNameless ? "Type your name first." : "Your team reads it beside your PC.", color::kMuted); // always there, so that nothing moves
    Title("Enter with a code");
    Line("Somebody of the team gives you the code. They let you in after that.", color::kMuted);
    ImGui::BeginDisabled(isNameless || isWaiting);
    if (TextButton(icon::kKey, "Type the code...", true)) app.team.secrets.AskCode(app, m_name);
    ImGui::EndDisabled();
    ImGui::Spacing();
    Title("Make a network");
    Line("You need a server of your own. Its address and its password are in the guide of the server.", color::kMuted);
    TextField("Server", "relay.example.com", m_server, "The address of your server, without the password");
    ImGui::BeginDisabled(isNameless || IsEmpty(m_server) || isWaiting);
    if (TextButton(icon::kUsers, "Make the network...")) app.team.secrets.AskPassword(app, m_server, m_name);
    ImGui::EndDisabled();
}

void TeamPage::DrawStop(App& app, const char* label) {
    if (TextButton(icon::kX, label)) app.team.Press(app, "team.leave");
}

void TeamPage::DrawMaking(App& app, const Json& board) {
    if (board["door"] != false || !board.value("busy", "").empty()) return Line("Making the network...", color::kText), DrawStop(app, "Stop");
    Line("The server does not answer. Type the password again to go on.", color::kGold);
    if (TextButton(icon::kKey, "Type the password...", true)) app.team.secrets.AskPassword(app, board.value("server", ""), m_name);
    StayInRow(icon::kX, "Stop");
    DrawStop(app, "Stop");
}

void TeamPage::DrawKnocking(App& app, const Json& board) {
    const Json waits = board.value("waits", Json());
    const std::string inviter = waits.is_object() ? waits.value("inviter", "") : "", who = inviter.empty() ? "who invited you" : inviter;
    Line("Waits for " + who, color::kText);
    if (waits.is_object()) {
        PushText(GetFonts().bold, metric::kHeading);
        Line("Number of this PC: " + Spoken(waits.value("number", "")), color::kText);
        ImGui::PopFont();
    }
    Line((inviter.empty() ? "They" : inviter) + " will ask you for it. You can close NextEditor: the knock waits at the server.", color::kMuted);
    ImGui::Spacing();
    DrawStop(app, "Stop waiting");
}

void TeamPage::DrawMember(App& app, const Json& board) {
    const Json &can = board["can"], &people = board["people"];
    size_t on = 0, all = 0;
    std::string rows;
    for (const Json& knock : board["knocks"]) rows += knock["knock"].get<std::string>() + " ";
    for (const Json& person : people)
        for (const Json& pc : person["pcs"]) {
            const std::string way = pc["way"];
            on += way == "here" || way == "direct" || way == "relay", ++all, rows += pc["id"].get<std::string>() + " ";
        }
    rows += app.team.projects.Sign() + app.team.lending.Sign();
    if (rows != m_rows) m_rows = rows, m_movedAt = ImGui::GetTime();
    const bool hasMoved = ImGui::GetTime() - m_movedAt < kMayBePressed;
    if (hasMoved) app.host.Wake(); // so that the buttons come on by themselves
    if (board["door"] == false) Line("The server does not answer. The PCs of the team still find each other. Nobody can enter or be taken out until it is back.", color::kGold);
    const std::string count = std::format("{} of {} {} on", on, all, all == 1 ? "PC" : "PCs");
    m_lines.push_back(count);
    AlignToButton();
    Tinted(Labeled(icon::kCircleCheck, count).c_str(), color::kGreen);
    if (can.value("code", false)) {
        StayInRow(icon::kPlus, "Code for a new member");
        ImGui::BeginDisabled(app.team.IsWaiting());
        if (TextButton(icon::kPlus, "Code for a new member", people.size() < 2)) app.team.secrets.ShowCode(app);
        ImGui::EndDisabled();
    }
    ImGui::BeginDisabled(hasMoved || app.team.IsWaiting());
    DrawKnocks(app, board);
    Title(app.team.projects.Title());
    app.team.projects.Draw(app);
    m_lines.insert(m_lines.end(), app.team.projects.shown.begin(), app.team.projects.shown.end());
    Title(app.team.lending.services.Title());
    app.team.lending.DrawServices(app);
    m_lines.insert(m_lines.end(), app.team.lending.services.shown.begin(), app.team.lending.services.shown.end());
    Title(app.team.lending.Title());
    app.team.lending.Draw(app);
    m_lines.insert(m_lines.end(), app.team.lending.shown.begin(), app.team.lending.shown.end());
    Title("People");
    for (const Json& person : people) DrawPerson(app, board, person);
    ImGui::Spacing();
    if (board.value("wantsSecond", false)) Line("If this PC dies, nobody can enter or be taken out. Make somebody you trust as yourself a second owner.", color::kGold), ImGui::Spacing();
    if (can.value("takeOver", false)) {
        if (TextButton(icon::kShieldCheck, "Take the place of the owner")) {
            const auto owner = std::ranges::find_if(people, [](const Json& each) { return each["role"] == "owner"; });
            app.team.Ask({"Take the place of the owner?", "Every PC of " + (owner == people.end() ? "the owner" : (*owner)["name"].get<std::string>()) + " is taken out, and you are the owner.", icon::kShieldCheck, "Take the place", "team.take-over"});
        }
        StayInRow(icon::kLogOut, "Leave the team");
    }
    ImGui::EndDisabled();
    ImGui::BeginDisabled(hasMoved);
    if (TextButton(icon::kLogOut, "Leave the team")) {
        const bool isOnlyOwner = board.value("role", "") == "owner" && std::ranges::none_of(people, [](const Json& each) { return each["role"] == "second"; });
        app.team.Ask({"Leave the team?", std::string("This PC forgets its key, and comes back only with a new code. The others see it as off until an owner takes it out.") + (isOnlyOwner ? " You are the only owner: after this nobody can enter or be taken out." : ""), icon::kLogOut, "Leave", "team.leave"});
    }
    ImGui::EndDisabled();
}

void TeamPage::DrawKnocks(App& app, const Json& board) {
    if (!board["can"].value("answer", false)) return;
    const Json& knocks = board["knocks"];
    const int others = board.value("otherKnocks", 0);
    if (knocks.empty() && !others) return;
    Title("Who knocks");
    const bool isOwner = board.value("role", "") == "owner";
    for (const Json& knock : knocks) {
        const std::string id = knock["knock"];
        const auto answer = [&](bool isYes, const std::string& person) {
            Json given{{"knock", id}, {"yes", isYes}};
            if (!person.empty()) given["person"] = person;
            app.team.Press(app, "team.answer", std::move(given));
        };
        ImGui::PushID(id.c_str());
        Line(std::format("{}, on {}, wants to enter. Number on their screen: {}", knock["name"].get<std::string>(), knock["pc"].get<std::string>(), Spoken(knock["number"])), color::kText);
        if (TextButton(icon::kCheck, "Let in")) answer(true, "");
        StayInRow(icon::kUsers, "Another PC of...");
        if (TextButton(icon::kUsers, "Another PC of...")) ImGui::OpenPopup("##whose");
        if (BeginMenuPopup("##whose")) {
            for (const Json& person : board["people"]) // the network lets a second owner do this only for members and for themselves
                if ((isOwner || person["role"] == "member" || person.value("isMe", false)) && MenuEntry(person["name"].get<std::string>().c_str(), icon::kUser)) answer(true, person["person"]);
            ImGui::EndPopup();
        }
        StayInRow(icon::kX, "No");
        if (TextButton(icon::kX, "No")) answer(false, "");
        ImGui::PopID();
        ImGui::Spacing();
    }
    if (!knocks.empty()) Line("Ask for the number by voice or chat. Let in only if it is the same.", color::kGold);
    if (others) Line(std::format("{} more {} to enter with a code that this PC does not have.", others, others == 1 ? "wants" : "want"), color::kMuted);
}

void TeamPage::DrawPerson(App& app, const Json& board, const Json& person) {
    const Json &can = board["can"], &pcs = person["pcs"];
    const std::string id = person["person"], name = person["name"], role = person["role"];
    const bool isMe = person.value("isMe", false), isSecond = role == "second";
    const bool canTakeOut = can.value("remove", false) && !isMe && role != "owner" && (!isSecond || board.value("role", "") == "owner");
    const bool canBeSecond = can.value("second", false) && !isMe && role != "owner";
    ImGui::PushID(id.c_str());
    const std::string roles = std::string(role == "owner" ? "owner" : isSecond ? "second owner" : "") + (isMe ? role == "member" ? "you" : ", you" : "");
    const char* change = isSecond ? "Not second owner any more" : "Make second owner";
    const float gap = ImGui::GetStyle().ItemSpacing.x, buttons = (canBeSecond ? TextButtonWidth(icon::kShieldCheck, change) + gap : 0) + (canTakeOut ? TextButtonWidth(icon::kTrash2, "Take out") : 0);
    const float from = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x, after = roles.empty() ? 0 : ImGui::CalcTextSize(roles.c_str()).x + gap;
    m_lines.push_back(name + (roles.empty() ? "" : " (" + roles + ")"));
    AlignToButton();
    ClippedText(name.c_str(), std::max(Px(80), width - buttons - after - gap), color::kText);
    if (!roles.empty()) ImGui::SameLine(), Muted(roles.c_str());
    if (buttons > 0) ImGui::SameLine(from + width - buttons);
    if (canBeSecond) {
        if (TextButton(icon::kShieldCheck, change))
            app.team.Ask({isSecond ? "Is " + name + " no second owner any more?" : "Make " + name + " a second owner?",
                          isSecond ? "They stay in the team, and can no more let people in or take people out." : "They can let people in, take people out, and take your place. Choose somebody you trust as yourself.", icon::kShieldCheck,
                          isSecond ? "Not any more" : "Make second owner", "team.second", {{"person", id}, {"isSecond", !isSecond}}});
        if (canTakeOut) ImGui::SameLine();
    }
    if (canTakeOut && TextButton(icon::kTrash2, "Take out"))
        app.team.Ask({"Take " + name + " out?", "Their PCs reach nobody from now on. What they downloaded stays with them.", icon::kTrash2, "Take out", "team.remove", {{"person", id}}});
    for (const Json& pc : pcs) DrawPc(app, person, pc, canTakeOut && pcs.size() > 1);
    ImGui::Spacing();
    ImGui::PopID();
}

void TeamPage::DrawPc(App& app, const Json& person, const Json& pc, bool canTakeOut) {
    const std::string id = pc["id"], name = pc["pc"];
    const Look look = LookOf(pc);
    const float from = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
    const float right = canTakeOut ? TextButtonWidth(icon::kTrash2, "Take out") : 0, way = std::min(Px(kWay), width * 0.4f);
    m_lines.push_back(name + ": " + look.text);
    ImGui::PushID(id.c_str());
    ImGui::SetCursorPosX(from + Px(kPc));
    AlignToButton();
    ClippedText(name.c_str(), way- Px(kPc + metric::kMargin), color::kMuted);
    ImGui::SameLine(from + way);
    ClippedText(Labeled(look.image, look.text).c_str(), width - way - right - Px(metric::kMargin), look.tint);
    if (canTakeOut) {
        ImGui::SameLine(from + width - right);
        if (TextButton(icon::kTrash2, "Take out"))
            app.team.Ask({"Take " + name + " out?", "This PC of " + person["name"].get<std::string>() + " reaches nobody from now on. What it downloaded stays there.", icon::kTrash2, "Take out", "team.remove", {{"person", person["person"]}, {"id", id}}});
    }
    ImGui::PopID();
}

std::string TeamPage::State() const {
    Json shown = m_desk;
    shown["lines"] = m_lines;
    return "\"team\":" + shown.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace next
