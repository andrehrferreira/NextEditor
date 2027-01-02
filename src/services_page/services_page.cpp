#include "services_page/services_page.h"
#include "agent/accounts.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <ctime>
#include <format>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <ranges>
#include <set>

namespace next {
namespace {

constexpr float kMostWidth = 860;
/// Columns of a row, from its left: the number, the name and how it is.
constexpr float kNumber = 22, kName = 34, kState = 190, kModelWidth = 210, kRowHeight = 32;
constexpr const char* kDragged = "service";
/// Seconds that the host may keep the page waiting for news, and before the page asks again after an error.
constexpr int kWaitsForNews = 30;
constexpr double kTriesAgain = 2;
constexpr size_t kMostEnded = 5;

struct Look {
    const char* image;
    ImU32 tint;
    const char* text;
};

Look LookOf(const std::string& state) {
    if (state == "ready") return {icon::kCircleCheck, color::kGreen, "Ready"};
    if (state == "no credit") return {icon::kCircle, color::kGold, "No credit"};
    if (state == "key refused") return {icon::kTriangleAlert, color::kRed, "Key refused"};
    if (state == "no key") return {icon::kKey, color::kGold, "No key yet"};
    if (state == "not set up") return {icon::kPower, color::kFaint, "Name it below"};
    if (state == "off") return {icon::kPower, color::kFaint, "Off"};
    return {icon::kMinus, color::kFaint, "Not here yet"};
}

/// Of one that a colleague lends. Less than one thing that is left is none.
bool IsAtMost(const Json& use) { return use[0].get<double>() + 1 > use[1].get<double>(); }

Look LookOfLent(const Json& lent) {
    if (!lent["isOn"]) return {icon::kPower, color::kFaint, "Their PC is off"};
    if (IsAtMost(lent["week"])) return {icon::kCircleX, color::kGold, "At your limit until Monday"};
    if (IsAtMost(lent["day"])) return {icon::kCircleX, color::kGold, "At your limit today"};
    return lent["why"].get_ref<const std::string&>().empty() ? LookOf("ready") : Look{icon::kCircle, color::kGold, "Not ready now"};
}

/// "14:10", with the day when it is not today.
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

std::string LengthText(int64_t seconds) { return seconds < 60 ? std::format("{} s", seconds) : std::format("{} min {} s", seconds / 60, seconds % 60); }

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

/// Beside what asks for a key of Kimi or of the router.
void DrawWayOfPlans(App& app) {
    Wrapped("With a plan of Kimi or Grok, a conversation needs no key: log in on the page Accounts.", color::kMuted);
    if (TextButton(icon::kUsers, "Log in with a plan")) app.chat.ShowAccounts(app);
}

} // namespace

void ServicesPage::Refresh(App& app) {
    if (m_board->isAsking || app.link.Now() != HostLink::State::On || ImGui::GetTime() < m_board->nextTry) return;
    m_board->isAsking = true;
    app.link.Ask("services.list", {{"after", m_board->now.value("version", 0LL)}, {"seconds", kWaitsForNews}}, [board = std::weak_ptr(m_board)](Json answer, const std::string& problem) {
        const auto known = board.lock();
        if (!known) return;
        known->isAsking = false;
        if (problem.empty()) known->now = std::move(answer);
        else known->nextTry = ImGui::GetTime() + kTriesAgain, known->now = nullptr;
    });
}

void ServicesPage::Tell(App& app, const char* operation, Json parameters) {
    m_board->problem.clear();
    app.link.Ask(operation, std::move(parameters), [board = std::weak_ptr(m_board)](const Json&, const std::string& problem) {
        if (const auto known = board.lock()) known->problem = problem;
    });
}

void ServicesPage::Draw(App& app) {
    if (m_board->now.is_null()) m_board->now = Json::object();
    Refresh(app);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(24), Px(16)));
    ImGui::BeginChild("##services", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    PushText(nullptr, metric::kTitleText);
    ImGui::TextUnformatted("AI Services");
    ImGui::PopFont();
    ImGui::BeginChild("##column", {std::min(ImGui::GetContentRegionAvail().x, Px(kMostWidth)), 0}, ImGuiChildFlags_AutoResizeY);
    Wrapped("One place for every project and every session. A session asks for a picture, and the first service of the list that has credit makes it. The keys stay here: no session and no project gets one.", color::kMuted);
    ImGui::Spacing();
    DrawOpenRouter(app);
    const HostLink::State state = app.link.Now();
    if (!GetSettings().On("host.enabled")) {
        ImGui::TextWrapped("The services run in a program of their own, one for all the windows, and it is off.");
        ImGui::Spacing();
        if (TextButton(icon::kPower, "Turn it on", true)) GetSettings().layers.editor["host.enabled"] = true;
    } else if (state == HostLink::State::Stopped) {
        Wrapped(app.link.Problem(), color::kGold);
        ImGui::Spacing();
        if (TextButton(icon::kRefreshCw, "Start it again", true)) app.link.StartAgain();
    } else if (!m_board->now.contains("kinds")) {
        Muted(state == HostLink::State::Off ? "This window has no store, so it has no services" : "Asking the host...");
    } else if (app.keyImport.IsOpen()) {
        app.keyImport.Draw(app);
    } else {
        if (!m_board->problem.empty()) Wrapped(m_board->problem, color::kGold);
        ImGui::BeginDisabled(IsAgentInput());
        if (TextButton(icon::kDownload, "Bring keys from .env files")) app.keyImport.Open(app);
        ImGui::EndDisabled();
        ImGui::Spacing();
        const Json board = m_board->now; // an answer may come while it is drawn
        if (const std::string wrong = board.value("countProblem", ""); !wrong.empty()) Wrapped(wrong, color::kGold);
        if (const std::string wrong = m_weekLimit.value("problem", ""); !wrong.empty()) Wrapped(wrong, color::kGold);
        WeekLimit::DrawWhyOff();
        m_lent = Json::object();
        for (const Json& kind : board["kinds"]) DrawKind(app, kind);
        ImGui::Spacing();
        Wrapped("A limit counts only what this editor uses from Monday on. What others use with this key is not in it, nor what a program asks with a key of its own, such as the gate of Rulebook.", color::kMuted);
        app.programAccess.Draw(app, board.value("programs", Json::object()));
        app.ownScript.Draw(app, board.value("own", Json()));
        DrawJobs();
    }
    ImGui::EndChild();
    ImGui::EndChild();
    m_import = app.keyImport.State();
    m_programs = app.programAccess.State();
    m_weekLimit = app.weekLimit.State();
    m_ownScript = app.ownScript.State();
}

void ServicesPage::DrawOpenRouter(App& app) {
    ModelService& others = app.chat.shared.others;
    others.Want();
    if (others.IsStarting()) app.host.Wake();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted("Conversations with other models");
    ImGui::PopFont();
    Wrapped("With a key of OpenRouter, a conversation can go on with MiniMax and other models: choose one in the list of models below the message box, or in the account of the conversation. It is an experiment, because Claude Code is made for the models of Anthropic, and each answer is paid from your credit at OpenRouter.", color::kMuted);
    if (!others.Problem().empty()) Wrapped(others.Problem(), color::kGold);
    else Wrapped(others.IsStarting() ? "Looking for the key..." : others.HasKey() ? "The key of OpenRouter is kept" : "There is no key of OpenRouter yet", others.HasKey() ? color::kText : color::kGold);
    // Always there, so that what is below does not move under the mouse when the answer comes.
    const bool isStarting = others.IsStarting();
    ImGui::BeginDisabled(isStarting || !others.Problem().empty());
    if (TextButton(icon::kKey, isStarting ? "One moment..." : others.HasKey() ? "Change the key of OpenRouter" : "Type the key of OpenRouter", !isStarting && !others.HasKey())) app.serviceKey.Ask(kOpenRouterAccount, "OpenRouter");
    ImGui::EndDisabled();
    others.LookAtRouter();
    if (others.IsRouterThere()) Wrapped(others.HasKey(kRouterAccount) ? "Grok and Kimi of your router are in the same list, by your plans there" : "Your router has Grok and Kimi for the same list, when its key is typed below, at Local router", color::kMuted);
    DrawWayOfPlans(app);
    ImGui::Spacing();
}

void ServicesPage::DrawKind(App& app, const Json& kind) {
    const std::string id = kind["id"], title = kind["title"];
    const Json services = m_board->now["order"][id];
    ImGui::PushID(id.c_str());
    ImGui::Spacing();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(title.c_str());
    ImGui::PopFont();
    for (size_t i = 0; i < services.size(); ++i) DrawService(app, id, services, i);
    if (!m_lent.empty() && !m_lent.contains("sees")) DrawWhatTheySee(); // once, below the first list with one
    if (id == "chat") DrawWayOfPlans(app); // Kimi and the router are there
    ImGui::PopID();
}

void ServicesPage::DrawService(App& app, const std::string& kind, const Json& services, size_t index) {
    const Json& row = services[index];
    const std::string id = row["service"], name = row["name"], state = row["state"];
    const Json more = m_board->now["services"][id], lent = more.value("lent", Json::object()).value(kind, Json());
    const float width = ImGui::GetContentRegionAvail().x, line = ImGui::GetTextLineHeight(), middle = (Px(kRowHeight) - line) / 2;
    const float button = Px(metric::kAction), field = Px(metric::kField), box = Px(metric::kCheckbox), nameWidth = Px(kState - kName - kNumber / 2);
    // The name of a colleague can be long. Then it has the line for itself.
    const float wholeWidth = width - Px(kName) - box - button - 2 * Px(metric::kMargin + metric::kGap);
    const bool isLong = !lent.is_null() && ImGui::CalcTextSize(name.c_str()).x > nameWidth;
    const float height = Px(kRowHeight) + (isLong ? ImGui::CalcTextSize(name.c_str(), nullptr, false, wholeWidth).y - line : 0);
    const ImVec2 from = ImGui::GetCursorPos();
    ImGui::PushID(id.c_str());

    // The order with this one moved to the place of another.
    const auto move = [&](size_t source, size_t target) {
        std::vector<std::string> order;
        for (const Json& each : services) order.push_back(each["service"]);
        const std::string moved = order[source];
        order.erase(order.begin() + static_cast<std::ptrdiff_t>(source));
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(target), moved);
        Tell(app, "services.order", {{"kind", kind}, {"services", order}});
    };
    ImGui::SetNextItemAllowOverlap();
    ImGui::Selectable("##row", false, 0, {width, height});
    NameItem(kind + " " + name);
    if (services.size() > 1 && ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload((kDragged + kind).c_str(), &index, sizeof index);
        ImGui::TextUnformatted(name.c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload((kDragged + kind).c_str())) move(*static_cast<const size_t*>(payload->Data), index);
        ImGui::EndDragDropTarget();
    }
    const auto at = [&](float x) { ImGui::SetCursorPos({from.x + x, from.y + middle}); };
    const bool isBuilt = more["models"].contains(kind), isOwn = more.value("isOwn", false); // for this kind of work, and with no key and no model to name
    at(Px(metric::kMargin));
    Tinted(std::to_string(index + 1).c_str(), color::kFaint);
    at(Px(kName));
    if (isLong) {
        ImGui::PushTextWrapPos(from.x + Px(kName) + wholeWidth);
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopTextWrapPos();
    } else ClippedText(name.c_str(), nameWidth, isBuilt ? color::kText : color::kMuted);
    const bool isAtLimit = state == "ready" && WeekLimit::IsReached(m_board->now, id, kind);
    const Look look = isAtLimit ? Look{icon::kCircleX, color::kGold, "At your limit"} : !lent.is_null() && state != "off" ? LookOfLent(lent) : LookOf(state);
    std::string words = state == "not set up" && lent.is_null() && more.value("isOfTeam", false) ? "Nobody lends it now" : look.text;
    const bool isMarked = state == "no credit" || state == "key refused";
    if (const int64_t until = isMarked ? row.value("until", int64_t{0}) : 0; until) words += " until " + TimeText(until);
    else if (isMarked && row.contains("since")) words += " since " + TimeText(row["since"]);
    if (state == "ready" && !isAtLimit && more.contains("credit")) words = more["credit"]; // which says that it is ready, in less room
    if (state == "ready" && !isAtLimit && row.contains("asksFirst")) words += ", asks first";
    if (isLong) ImGui::SetCursorPos({from.x + Px(kState), from.y + height});
    else at(Px(kState));
    Tinted(Labeled(look.image, words).c_str(), look.tint);
    const float below = isLong ? ImGui::GetCursorPosY() : from.y + height;

    // From the right: on or off, up, and what this state needs.
    float right = from.x + width - Px(metric::kMargin);
    const auto place = [&](float across, float high) { right -= across, ImGui::SetCursorPos({right, from.y + (height - high) / 2}), right -= Px(metric::kGap); };
    place(box, box);
    if (isBuilt) {
        bool isOn = more["isOn"];
        if (Checkbox("##on", &isOn)) Tell(app, "services.set", {{"service", id}, {"isOn", isOn}});
        Tooltip(isOn ? "Turn off for every kind of work" : "Turn on");
    }
    place(button, button);
    if (IconButton("up", icon::kArrowUp, "Ask this one earlier", false, index > 0)) move(index, index - 1);
    if (isBuilt && !isOwn) {
        const auto pressed = [&](const char* image, const char* label, bool isMain) {
            const float across = ImGui::CalcTextSize(Labeled(image, label).c_str()).x + 2 * Px(metric::kMargin);
            return place(across, field), TextButton(image, label, isMain, across);
        };
        const bool hasKey = more["hasKey"];
        if (hasKey) {
            place(button, button);
            if (IconButton("forget", icon::kTrash2, "Forget the key")) Tell(app, "services.key", {{"service", id}});
        }
        const char* text = hasKey ? "Change the key" : state != "no key" && more["isKeyOptional"] ? "Add a key" : "Type the key";
        if (pressed(icon::kKey, text, state == "no key" || state == "key refused")) app.serviceKey.Ask(id, name);
        if (isMarked && pressed(icon::kRotateCcw, "Try again", false)) Tell(app, "services.retry", {{"service", id}});
    }
    ImGui::SetCursorPos({from.x, below});
    if (!lent.is_null()) DrawLeft(kind + " " + name, lent, words.c_str());
    if (isBuilt && !isOwn) {
        DrawModel(app, kind, id, more["models"][kind]);
        if (more["hasKey"] || state == "ready" || WeekLimit::IsKnown(m_board->now, id)) {
            // Beside the model when there is room, because each line counts on a page this long.
            const bool isBeside = width >= Px(kMostWidth);
            const float left = isBeside ? Px(kMostWidth - WeekLimit::kWidth) : Px(kState);
            if (isBeside) ImGui::SetCursorPosY(from.y + height - (field - ImGui::GetFrameHeight()) / 2); // its buttons are higher than the field of the model
            ImGui::SetCursorPosX(from.x + left);
            const Json& kinds = m_board->now["kinds"];
            const auto unit = std::ranges::find_if(kinds, [&](const Json& each) { return each["id"] == kind; });
            app.weekLimit.Draw(app, m_board->now, id, kind, unit == kinds.end() ? "" : unit->value("unit", ""));
            if (more.value("tellsDollars", false)) ImGui::SetCursorPosX(from.x + left), app.weekLimit.Draw(app, m_board->now, id, "dollars", WeekLimit::kDollarUnit);
        }
    }
    ImGui::Dummy({1, 0});
    ImGui::PopID();
}

void ServicesPage::DrawLeft(const std::string& name, const Json& lent, const char* state) {
    const auto of = [&](const char* when) { return std::format("{} of {}", WeekLimit::NumberText(lent[when][0], false), WeekLimit::NumberText(lent[when][1], false)); };
    const std::string left = std::format("{} today, {} this week", of("day"), of("week")), why = lent["why"];
    // At a limit, and with their PC off, the line above has said it.
    const bool saysWhy = lent["isOn"] && !why.empty() && !IsAtMost(lent["week"]) && !IsAtMost(lent["day"]);
    m_lent[name] = {{"state", state}, {"left", saysWhy ? why : left}};
    ImGui::Indent(Px(kState));
    Wrapped(saysWhy ? why : left, color::kMuted);
    Tooltip(std::format("What you used of it, in {}. {} set the limits.", lent["unit"].get<std::string>(), lent["person"].get<std::string>()).c_str());
    ImGui::Unindent(Px(kState));
}

void ServicesPage::DrawWhatTheySee() {
    std::set<std::string> people;
    for (const Json& service : m_board->now["services"])
        for (const Json& lent : service.value("lent", Json::object())) people.insert(lent["person"]);
    std::string names;
    for (size_t i = 0; const std::string& person : people) names += (!i ? "" : i + 1 == people.size() ? " and " : ", ") + person, ++i;
    const std::string sees = people.size() == 1 ? names + "'s PC sees what you ask for. It writes down that you asked, and not what." : "The PCs of " + names + " see what you ask for. They write down that you asked, and not what.";
    m_lent["sees"] = sees;
    ImGui::Spacing();
    Wrapped(sees, color::kMuted);
}

void ServicesPage::DrawModel(App& app, const std::string& kind, const std::string& service, const std::string& model) {
    const std::string place = kind + " " + service;
    const bool isEdited = m_edited == place;
    std::string text = isEdited ? m_model : model;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(kName));
    ImGui::AlignTextToFramePadding();
    Muted("Model");
    ImGui::SameLine(Px(kState));
    ImGui::SetNextItemWidth(Px(kModelWidth));
    const bool isEntered = ImGui::InputText("##model", &text, ImGuiInputTextFlags_EnterReturnsTrue);
    Tooltip("The name that this service gives to it. Empty for the usual one");
    if (ImGui::IsItemActive()) m_edited = place, m_model = text;
    if ((isEntered || ImGui::IsItemDeactivatedAfterEdit()) && text != model) Tell(app, "services.set", {{"service", service}, {"models", {{kind, text}}}});
    if (ImGui::IsItemDeactivated()) m_edited.clear();
    if (service != kRouterAccount || kind != "chat") return;
    const std::vector<RouterModel>& models = app.chat.shared.others.RouterModels();
    ImGui::SameLine();
    if (IconButton("models", icon::kChevronDown, models.empty() ? "Your router does not say now which models it has" : "The models of Grok and Kimi that your router has", false, !models.empty())) ImGui::OpenPopup("##models");
    if (!BeginMenuPopup("##models")) return;
    for (const RouterModel& each : models)
        if (MenuEntry(each.id.c_str(), each.id == model ? icon::kCheck : icon::kSparkles) && each.id != model) Tell(app, "services.set", {{"service", service}, {"models", {{kind, each.id}}}});
    ImGui::EndPopup();
}

void ServicesPage::DrawJobs() {
    const Json jobs = m_board->now["jobs"];
    ImGui::Spacing();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted("Being made");
    ImGui::PopFont();
    bool isEmpty = true;
    size_t ended = 0;
    for (const Json& job : jobs | std::views::reverse) {
        const std::string state = job["state"], words = job["words"];
        const bool isAsking = state == "asking", isWorking = isAsking || state == "working", isDone = state == "done";
        if (!isWorking && ++ended > kMostEnded) continue;
        isEmpty = false;
        const int64_t began = job["began"], end = isWorking ? Now() : job["ended"].get<int64_t>();
        if (isAsking) Tinted(Labeled(icon::kCircleAlert, "Asks you").c_str(), color::kGold);
        else Tinted(Labeled(isWorking ? icon::kLoaderCircle : isDone ? icon::kCheck : icon::kCircleX, isWorking ? "Working" : isDone ? "Done" : "Failed").c_str(), isWorking ? color::kBlue : isDone ? color::kGreen : color::kRed);
        ImGui::SameLine(Px(kState));
        ImGui::TextUnformatted(std::format("{}   {}   {}", job["id"].get<std::string>(), job["to"].get<std::string>(), job["project"].get<std::string>()).c_str());
        ImGui::SameLine();
        Muted(std::format("  {}   {}", job["service"].get<std::string>(), LengthText(end - began)).c_str());
        if (!words.empty()) ImGui::Indent(Px(kState)), Wrapped(words, isDone || isWorking ? color::kMuted : color::kGold), ImGui::Unindent(Px(kState));
    }
    if (isEmpty) Muted("Nothing now. Ask Claude for a picture, a 3D model, a voice or a sound.");
}

std::string ServicesPage::State() const {
    // A check reads what is on the page, and nothing here has a key.
    const auto text = [](const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); };
    return "\"aiServices\":" + text(m_board->now) + ",\"aiServicesProblem\":" + Quoted(m_board->problem) + ",\"keyImport\":" + text(m_import) + ",\"programAccess\":" + text(m_programs) + ",\"ownScript\":" + text(m_ownScript) + ",\"weekLimit\":" + text(m_weekLimit) + ",\"lentServices\":" + text(m_lent);
}

} // namespace next
