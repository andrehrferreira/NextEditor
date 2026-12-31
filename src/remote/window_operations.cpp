#include "app/app.h"
#include "app/hands.h"
#include "app/panels.h"
#include "platform/host.h"
#include "platform/png.h"
#include "remote/operations.h"
#include "services_page/question.h"
#include "services_page/services_page.h"
#include "ui/item_names.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <imgui_internal.h>
#include <stdexcept>

/// The window as a person uses it, for what has no operation of its own.
namespace next {
namespace {

/// Frames between two steps, enough for a popup to open or a panel to settle.
constexpr int kSettled = 4;
constexpr double kLongestWait = 10;
constexpr int kMostSteps = 200;

/// A conversation in a tab, or what came out of one.
bool IsInChat(const ImGuiWindow* window) {
    for (; window; window = window->ParentWindow)
        if (std::string_view(window->Name).contains("/##document" + std::string(kAgentDocument))) return true;
    return false;
}

/// Why an agent does not touch this window, empty when it does. The menus and lists that came out of a block count as the block.
std::string WhyNot(const App& app, const ImGuiWindow* window) {
    if (IsInChat(window)) return "This is the panel of the agent, which only the person uses";
    for (; window; window = window->ParentWindow) {
        const std::string_view name = window->Name; // with the names of all that it is inside of
        const auto isIn = [&](std::string_view part) { return name.contains(part); };
        if (isIn(kTrustNotice)) return "Only the person says which folders they trust";
        if (isIn(kServiceQuestion)) return "Only the person says what may be paid";
        if (isIn(kStorageQuestion)) return "Only the person says which folders are moved or cleaned";
        if (isIn("/##panel_") && IsInFront(app, BottomTab::Terminal)) return "Commands for the terminal go through your own tool for them, where the person can see and allow them";
        if (isIn("/##documentSettings_")) return "Settings are changed with the operation set_settings, or by the person";
        if (isIn("/##document" + std::string(kPullDocument)) || isIn("/##document" + std::string(kRepositoriesDocument) + "_")) return "Pull requests are for the person: a click there can spend their account or write in their name";
        if (isIn("/##document" + std::string(kServicesDocument) + "_")) return "AI Services are for the person: their keys, their order and what they may cost. The tool services tells how they are";
        if (isIn("/##document" + std::string(kBoardDocument) + "_")) return "The board is for the person: an answer there is a word of theirs. The tool board changes what it shows";
        if (isIn("/##documentPlugins_")) return "Plugins are for the operation plugin, and only the person allows one to run";
    }
    return "";
}

ImGuiWindow* WindowAt(ImVec2 place) {
    ImGuiWindow *window = nullptr, *under = nullptr;
    ImGui::FindHoveredWindowEx(place, false, &window, &under);
    return window;
}

/// Nobody answers a question in the place of the person.
void RefuseWhileAsking(App& app) {
    if (app.leaving) throw std::runtime_error(std::format("The editor asks the person {}. Wait for the answer", app.leaving->Question()));
    if (app.ssh.IsAsking()) throw std::runtime_error("The editor asks the person for an SSH passphrase, which only the person types");
    if (app.storagePage.IsAsking()) throw std::runtime_error("The editor asks the person about a folder that would be moved or cleaned. Wait for the answer");
    if (app.serviceKey.IsOpen()) throw std::runtime_error("The person types the key of a service, which nobody else sees");
    if (app.chat.TypesSecret()) throw std::runtime_error("The person fills in the form of an MCP server, which can have keys that nobody else sees");
    if (std::ranges::any_of(app.chat.Tabs(), [](const auto& tab) { return !tab->Questions().empty(); })) throw std::runtime_error("The person has a question of the agent to answer first");
}

Json NameOfFront(const App& app) { return app.HasDocument() ? Json(app.ActiveDocument()->Name()) : Json(); }

std::optional<Json> ReadWindow(App& app, RemoteCall& call) {
    if (!call.frames) NoteItems();
    if (call.frames < 2) return std::nullopt; // the items of a whole frame
    const std::string search = Plain(call.Get<std::string>("search", ""));
    Json panels = Json::object();
    for (const Json& item : Json::parse(ItemNames())) {
        const std::string panel = item[0].get<std::string>(), name = item[1].get<std::string>();
        if (IsInChat(WindowAt({item[2].get<float>(), item[3].get<float>()})) || !Plain(panel + name).contains(search)) continue;
        Json each = {name, item[2], item[3]};
        if (Json& list = panels[panel]; list.empty() || list.back() != each) list.push_back(std::move(each));
    }
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    Json window{{"size", {size.x, size.y}}, {"document", NameOfFront(app)}, {"panels", std::move(panels)}};
    if (const std::optional<WindowPlace> place = app.host.Place()) window["place"] = {place->left, place->top, place->right, place->bottom}, window["maximized"] = place->isMaximized;
    return window;
}

// ─── Input ──────────────────────────────────────────────────────────────────

struct Work {
    std::vector<std::string> steps;
    size_t next = 0;
    Hands hands;
    int wait = 0;
    /// Name that has to be on the window before the next step.
    std::string until;
    double giveUp = 0;
};

[[noreturn]] void Fail(const Work& work, const std::string& problem) {
    throw std::runtime_error(std::format("Step {}, {}: {}. The ones before it were done. The operation window gives the names", work.next, work.steps[work.next - 1], problem));
}

void Begin(App& app, Work& work) {
    const std::string& step = work.steps[work.next++];
    const size_t end = std::min(step.find(' '), step.size());
    const std::string verb = step.substr(0, end), rest = end < step.size() ? step.substr(end + 1) : "";
    work.wait = kSettled;
    if (verb == "wait") return void(work.wait = std::clamp(std::atoi(rest.c_str()), 0, 600));
    if (verb == "until") return void((work.until = rest, work.giveUp = ImGui::GetTime() + kLongestWait));
    if (!Hands::Knows(verb)) Fail(work, "there is no step " + verb);
    if (verb == "key" || verb == "type" || verb == "hold")
        if (const std::string problem = WhyNot(app, ImGui::GetCurrentContext()->NavWindow); !problem.empty()) Fail(work, problem);
    if (const std::string problem = work.hands.Begin(step); !problem.empty()) Fail(work, problem);
}

/// One frame of the work. True at its end.
bool Advance(App& app, Work& work) {
    if (app.serviceKey.IsOpen() || app.chat.TypesSecret()) RefuseWhileAsking(app); // also in the middle of a step, whose keys would go to the box
    if (work.hands.WillPress())
        if (const std::string problem = WhyNot(app, WindowAt(work.hands.Next())); !problem.empty()) Fail(work, problem);
    if (work.hands.Advance()) return work.wait = kSettled, false;
    if (const std::string problem = work.hands.TakeProblem(); !problem.empty()) Fail(work, problem);
    if (work.wait-- > 0) return false;
    if (!work.until.empty() && !FindItem(work.until)) {
        if (ImGui::GetTime() > work.giveUp) Fail(work, "it never came");
        return false;
    }
    work.until.clear();
    if (work.next == work.steps.size()) return true;
    RefuseWhileAsking(app);
    Begin(app, work);
    return false;
}

std::optional<Json> UseWindow(App& app, RemoteCall& call) {
    if (!call.frames) {
        RefuseWhileAsking(app);
        if (app.host.IsMinimized()) throw std::runtime_error("The window of the editor is minimized");
        const auto work = std::make_shared<Work>();
        for (const Json& step : call.parameters["steps"]) {
            if (!step.is_string()) throw std::runtime_error("steps has to be a list of texts, such as click \"Save\"");
            work->steps.push_back(step.get<std::string>());
        }
        if (work->steps.empty() || work->steps.size() > kMostSteps) throw std::runtime_error(std::format("steps has to have from 1 to {} of them", kMostSteps));
        NoteItems();
        work->wait = kSettled;
        call.notes["log"] = app.NextMessage();
        call.notes["held"] = true;
        call.cleanup = [work](App&) { work->hands.LetGo(), NoteAgentInput(); };
        call.take = [work, &app] { return Json(Advance(app, *work)); }; // the editor lives longer than any request
    }
    if (call.notes["held"].get<bool>() && ImGui::IsAnyMouseDown()) return std::nullopt; // the person ends first
    call.notes["held"] = false;
    NoteAgentInput();
    if (!call.take().get<bool>()) return std::nullopt;
    return Json{{"document", NameOfFront(app)}, {"messages", MessagesSince(app, call.notes["log"].get<long long>(), LogLevel::Info, 50)}};
}

std::optional<Json> Screenshot(App& app, RemoteCall& call) {
    constexpr int kUsualWidth = 1280, kWidest = 3840;
    if (app.serviceKey.IsOpen() || app.chat.TypesSecret()) RefuseWhileAsking(app);
    if (app.host.IsMinimized()) throw std::runtime_error("The window of the editor is minimized");
    if (!call.frames) {
        const int widest = std::clamp(call.Get("width", kUsualWidth), 64, kWidest);
        const auto taken = std::make_shared<PngText>();
        app.host.Capture([taken, widest](const unsigned char* pixels, int width, int height, int rowBytes) { *taken = MakePng(pixels, width, height, rowBytes, widest); }, {});
        call.take = [taken] { return taken->data.empty() ? Json() : Json{{"png", taken->data}, {"width", taken->width}, {"height", taken->height}}; };
    }
    Json answer = call.take();
    if (answer.is_null()) return std::nullopt;
    return answer;
}

} // namespace

std::vector<RemoteOperation> WindowOperations() {
    return {
        {"window", "What a person can press on the window of the editor now, by panel: name and place of each button, field, row and tab. The items of a menu are there after it opens. "
                   "A name with ## in front has no text on it, and what is outside of a list that scrolls is not there.",
         R"({"search": {"type": "string", "description": "Part of the name or of the panel"}})", {}, RemoteEffect::Reads, ReadWindow},
        {"window_input", "Uses the mouse and the keyboard in the window of the editor, as a person does. Only for what has no operation of its own: the others are faster and surer. "
                         "The panel of the agent, the terminal, the settings and the page of the plugins are refused. Take a screenshot of the window to see the result.",
         R"({"steps": {"type": "array", "items": {"type": "string"}, "description": "One after the other: click \"Save\", double \"side/main.cpp\", right \"side/main.cpp\", drag 300 200 500 200, move 300 200, wheel -2, key ctrl+z, type some text, hold shift, release shift, wait 10 (frames), until \"Save\" without quotes. A place is a name of the operation window, with its panel in front (side, center, bottom) and :2 for the second one, or x y in the pixels that it gives"}})",
         {"steps"}, RemoteEffect::UsesWindow, UseWindow},
        {"screenshot", "A picture of the window of the editor as it is now.", R"({"width": {"type": "integer", "description": "The widest that it can be, 1280 by default"}})", {}, RemoteEffect::UsesWindow, Screenshot},
    };
}

} // namespace next
