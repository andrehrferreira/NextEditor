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

namespace next {
namespace {

constexpr float kMostWidth = 860;
/// Columns of a row, from its left: the number, the name and how it is.
constexpr float kNumber = 22, kName = 34, kState = 190, kRowHeight = 32;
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
    if (state == "off") return {icon::kPower, color::kFaint, "Off"};
    return {icon::kMinus, color::kFaint, "Not here yet"};
}

/// "14:10", with the day when it is not today.
std::string TimeText(int64_t time) {
    const std::time_t seconds = time, now = Now();
    const std::tm then = *std::localtime(&seconds), today = *std::localtime(&now);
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
        for (const Json& kind : board["kinds"]) DrawKind(app, kind);
        DrawJobs();
    }
    ImGui::EndChild();
    ImGui::EndChild();
    m_import = app.keyImport.State();
}

void ServicesPage::DrawOpenRouter(App& app) {
    if (!kHasOtherModels) return;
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
    if (id == "chat") DrawWayOfPlans(app); // Kimi and the router are there
    ImGui::PopID();
}

void ServicesPage::DrawService(App& app, const std::string& kind, const Json& services, size_t index) {
    const Json& row = services[index];
    const std::string id = row["service"], name = row["name"], state = row["state"];
    const Json more = m_board->now["services"][id];
    const float height = Px(kRowHeight), width = ImGui::GetContentRegionAvail().x, middle = (height - ImGui::GetTextLineHeight()) / 2;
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
    const bool isBuilt = more["models"].contains(kind); // for this kind of work
    at(Px(metric::kMargin));
    Tinted(std::to_string(index + 1).c_str(), color::kFaint);
    at(Px(kName));
    ClippedText(name.c_str(), Px(kState - kName - kNumber / 2), isBuilt ? color::kText : color::kMuted);
    const Look look = LookOf(state);
    std::string words = look.text;
    const bool isMarked = state == "no credit" || state == "key refused";
    if (const int64_t until = isMarked ? row.value("until", int64_t{0}) : 0; until) words += " until " + TimeText(until);
    else if (isMarked && row.contains("since")) words += " since " + TimeText(row["since"]);
    if (state == "ready" && more.contains("credit")) words = more["credit"]; // which says that it is ready, in less room
    if (state == "ready" && row.contains("asksFirst")) words += ", asks first";
    at(Px(kState));
    Tinted(Labeled(look.image, words).c_str(), look.tint);

    // From the right: on or off, up, and what this state needs.
    const float button = Px(metric::kAction), field = Px(metric::kField), box = Px(metric::kCheckbox);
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
    if (isBuilt) {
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
    ImGui::SetCursorPos({from.x, from.y + height});
    if (const auto model = more["models"].find(kind); model != more["models"].end()) DrawModel(app, kind, id, model->get<std::string>());
    ImGui::Dummy({1, 0});
    ImGui::PopID();
}

void ServicesPage::DrawModel(App& app, const std::string& kind, const std::string& service, const std::string& model) {
    const std::string place = kind + " " + service;
    const bool isEdited = m_edited == place;
    std::string text = isEdited ? m_model : model;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(kName));
    ImGui::AlignTextToFramePadding();
    Muted("Model");
    ImGui::SameLine(Px(kState));
    ImGui::SetNextItemWidth(Px(300));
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
    return "\"aiServices\":" + text(m_board->now) + ",\"aiServicesProblem\":" + Quoted(m_board->problem) + ",\"keyImport\":" + text(m_import);
}

} // namespace next
