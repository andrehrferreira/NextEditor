#include "terminal/container_ports.h"
#include "agent/tool_look.h"
#include "agent/view_parts.h"
#include "app/app.h"
#include "app/hands.h"
#include "app/panels.h"
#include "machines/docker.h"
#include "machines/ports.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <charconv>
#include <format>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <memory>
#include <vector>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Longer than a message without a button, so that there is time to press it.
constexpr double kNoticeSeconds = 20;
/// It stays at least so long after the mouse left it.
constexpr double kAfterMouse = 3;
constexpr size_t kMostNotices = 3;
/// More ports than fit in it can be rolled.
constexpr float kListHeight = 300;
constexpr float kInsideWidth = 90, kHereWidth = 130;
/// No tool reaches a window that has the name of the questions in its own.
constexpr const char* kNotice = "###containerQuestionNotice";

struct PortNotice {
    unsigned short inside = 0;
    double until = 0;
};

struct PortsOfOne {
    PortPlaces places;
    fs::path file;
    std::string name;
    PortRules rules;
    std::unique_ptr<ContainerPorts> link;
    /// What the link said at its last change.
    unsigned long long changes = 0;
    bool isRead = false, isReady = false, isOver = false;
    std::string problem;
    std::vector<ContainerPort> list;
    std::vector<PortNotice> notices;
};

struct WindowPorts {
    std::vector<PortsOfOne> all;
    /// What the person writes to add one, and why it is no port.
    std::string number, problem;
    /// The last page that the person opened, for the checks. In those no browser opens.
    std::string opened;
};

WindowPorts& All() {
    static WindowPorts ports;
    return ports;
}

void Connect(PortsOfOne& one) {
    one.link = std::make_unique<ContainerPorts>();
    one.isRead = one.isReady = one.isOver = false;
    one.problem.clear(), one.list.clear(), one.notices.clear();
    one.link->Start(one.places, one.rules);
}

std::string AddressOf(const ContainerPort& port) { return std::format("http://127.0.0.1:{}", port.here); }

bool MayAct(App& app) {
    if (!IsAgentInput() && !app.containers.isDriven) return true;
    app.Log(LogLevel::Warning, "Container", "Only the person opens and closes the ports of a container");
    return false;
}

void OpenPage(App& app, const ContainerPort& port) {
    if (!MayAct(app)) return;
    All().opened = AddressOf(port);
    OpenLink(app, All().opened);
}

const ContainerPort* Find(const PortsOfOne& one, unsigned short inside) {
    const auto port = std::ranges::find(one.list, inside, &ContainerPort::inside);
    return port == one.list.end() ? nullptr : &*port;
}

std::string NewsOf(const PortsOfOne& one, const ContainerPort& port) {
    const std::string where = All().all.size() > 1 ? "the container of " + one.name : "the container";
    return std::format("Port {} is open in {}{}.", port.inside, where, port.here == port.inside ? "" : std::format(", and is {} here", port.here));
}

void Read(App& app, PortsOfOne& one) {
    const unsigned long long changes = one.link->Changes();
    if (std::exchange(one.isRead, true) && changes == one.changes) return;
    one.changes = changes;
    const std::vector<unsigned short> news = one.link->TakeNews(); // before the list, which has all of their ports then
    one.isReady = one.link->IsReady(), one.problem = one.link->Problem(), one.list = one.link->List();
    if (const bool wasOver = std::exchange(one.isOver, one.link->IsOver()); one.isOver && !wasOver && !one.problem.empty())
        app.Notify(LogLevel::Warning, "Container", std::format("The ports of {} do not come here. {}", one.name, one.problem));
    for (const unsigned short inside : news) {
        const ContainerPort* port = Find(one, inside);
        if (!port || !port->here) continue;
        std::erase_if(one.notices, [&](const PortNotice& each) { return each.inside == inside; });
        one.notices.push_back({inside, ImGui::GetTime() + kNoticeSeconds});
        app.Log(LogLevel::Info, "Container", NewsOf(one, *port));
    }
    std::erase_if(one.notices, [&](const PortNotice& each) {
        const ContainerPort* port = Find(one, each.inside);
        return !port || !port->here || !port->isInside;
    });
}

void DrawPort(App& app, PortsOfOne& one, const ContainerPort& port) {
    ImGui::PushID(port.inside);
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    Tinted(std::to_string(port.inside).c_str(), color::kText);
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    Tinted(port.here ? std::format("127.0.0.1:{}", port.here).c_str() : "not open", port.here ? color::kText : color::kMuted);
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    if (!port.label.empty()) Wrapped(port.label, color::kText);
    if (!port.problem.empty()) Wrapped(port.problem, color::kRed);
    else if (!port.isInside) Wrapped("Nothing listens in the container", color::kMuted);
    ImGui::TableNextColumn();
    if (port.here) {
        if (TextButton(icon::kExternalLink, "Open")) OpenPage(app, port);
        NameItem(std::format("Open {}", port.inside));
        ImGui::SetItemTooltip("Opens %s in your browser", AddressOf(port).c_str());
        ImGui::SameLine();
        if (CopyButton("copy", "Copy the address") && MayAct(app)) ImGui::SetClipboardText(AddressOf(port).c_str());
        NameItem(std::format("Copy the address of {}", port.inside));
        ImGui::SameLine();
        if (IconButton("close", icon::kX, "Close it here. In the container it goes on") && MayAct(app)) one.link->Close(port.inside);
        NameItem(std::format("Close {}", port.inside));
    } else {
        if (TextButton(icon::kPlug, "Connect") && MayAct(app)) one.link->Open(port.inside);
        NameItem(std::format("Connect {}", port.inside));
        ImGui::SetItemTooltip("Makes it a port of this PC too, only for programs on it");
    }
    ImGui::PopID();
}

void DrawList(App& app, PortsOfOne& one) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float buttons = TextButtonWidth(icon::kExternalLink, "Open") + 2 * (Px(metric::kAction) + style.ItemSpacing.x);
    ImGui::SetNextWindowSizeConstraints({0, 0}, {FLT_MAX, Px(kListHeight)});
    ImGui::BeginChild("##ports", {0, 0}, ImGuiChildFlags_AutoResizeY);
    if (ImGui::BeginTable("##list", 4)) {
        ImGui::TableSetupColumn("In the container", ImGuiTableColumnFlags_WidthFixed, Px(kInsideWidth));
        ImGui::TableSetupColumn("On this PC", ImGuiTableColumnFlags_WidthFixed, Px(kHereWidth));
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("##buttons", ImGuiTableColumnFlags_WidthFixed, std::max(buttons, TextButtonWidth(icon::kPlug, "Connect")));
        for (const char* title : {"Container", "This PC", "Name"}) ImGui::TableNextColumn(), Muted(title);
        for (const ContainerPort& port : std::vector(one.list)) DrawPort(app, one, port); // a button changes the list
        ImGui::EndTable();
    }
    ImGui::EndChild();
}

/// The field for a port that did not come by itself.
void DrawAdd(App& app, PortsOfOne& one) {
    WindowPorts& all = All();
    const FieldRow row;
    ImGui::SetNextItemWidth(-TextButtonWidth(icon::kPlus, "Add") - ImGui::GetStyle().ItemSpacing.x);
    bool isAdded = ImGui::InputTextWithHint("##number", "Another port of the container, such as 3000", &all.number, ImGuiInputTextFlags_EnterReturnsTrue);
    NameItem("Another port");
    ImGui::SameLine();
    isAdded |= TextButton(icon::kPlus, "Add");
    if (isAdded && MayAct(app)) {
        std::erase(all.number, ' ');
        unsigned short port = 0;
        const char* end = all.number.data() + all.number.size();
        const auto [at, fault] = std::from_chars(all.number.data(), end, port);
        all.problem = fault == std::errc() && at == end && port ? "" : "A port is a number from 1 to 65535";
        if (all.problem.empty()) one.link->Open(port), all.number.clear();
    }
    if (!all.problem.empty()) Wrapped(all.problem, color::kRed);
}

} // namespace

void BeginPorts(const ContainerPlace& place, const fs::path& file, const std::string& name, const PortRules& rules) {
    std::vector<PortsOfOne>& all = All().all;
    std::erase_if(all, [&](const PortsOfOne& each) { return each.file == file && each.places.container != place.container; }); // the one before it was made anew
    const auto known = std::ranges::find_if(all, [&](const PortsOfOne& each) { return each.places.container == place.container; });
    if (known != all.end() && !known->link->IsOver()) return;
    PortsOfOne& one = known != all.end() ? *known : all.emplace_back();
    one.places = {FindDocker(), place.context, place.container, OwnProgram().parent_path()};
    one.file = file, one.name = name, one.rules = rules;
    Connect(one);
}

void EndPorts(const std::string& container) {
    std::erase_if(All().all, [&](const PortsOfOne& each) { return each.places.container == container; });
}

void EndAllPorts() { All().all.clear(); }

void ReadPorts(App& app) {
    for (PortsOfOne& one : All().all) Read(app, one);
}

// ─── What the person sees ───────────────────────────────────────────────────

float DrawPortNotice(App& app) {
    const double now = ImGui::GetTime();
    size_t count = 0;
    for (PortsOfOne& one : All().all) {
        std::erase_if(one.notices, [&](const PortNotice& each) { return each.until < now; });
        if (one.notices.size() > kMostNotices) one.notices.erase(one.notices.begin(), one.notices.end() - kMostNotices);
        count += one.notices.size();
    }
    if (!count) return 0;
    const ImGuiViewport* viewport = FrontViewport();
    ImGui::SetNextWindowViewport(viewport->ID);
    ImGui::SetNextWindowPos({viewport->Pos.x + viewport->Size.x - Px(16), viewport->Pos.y + viewport->Size.y - Px(44)}, ImGuiCond_Always, {1, 1});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(14), Px(metric::kMargin)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kSurface);
    // The person may be typing, so it does not take the keyboard.
    ImGui::Begin(kNotice, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    const bool isUnderMouse = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    // The buttons of all stand in one column, after the widest text.
    float widest = 0;
    for (const PortsOfOne& one : All().all)
        for (const PortNotice& each : one.notices)
            if (const ContainerPort* port = Find(one, each.inside)) widest = std::max(widest, ImGui::CalcTextSize(Labeled(icon::kInfo, NewsOf(one, *port)).c_str()).x);
    const float buttons = ImGui::GetCursorStartPos().x + widest + Px(14);
    for (PortsOfOne& one : All().all) {
        for (PortNotice& each : one.notices) {
            const ContainerPort* port = Find(one, each.inside);
            if (!port) continue;
            ImGui::PushID(&one), ImGui::PushID(each.inside);
            if (isUnderMouse) each.until = std::max(each.until, now + kAfterMouse);
            ImGui::AlignTextToFramePadding();
            Tinted(Labeled(icon::kInfo, NewsOf(one, *port)).c_str(), color::kText);
            ImGui::SameLine(buttons);
            if (TextButton(icon::kExternalLink, "Open", true)) OpenPage(app, *port), each.until = 0;
            NameItem(std::format("Open the page of {}", each.inside));
            ImGui::SetItemTooltip("Opens %s in your browser", AddressOf(*port).c_str());
            ImGui::SameLine();
            if (IconButton("away", icon::kX, "Close the notice")) each.until = 0;
            NameItem(std::format("Close the notice of {}", each.inside));
            ImGui::PopID(), ImGui::PopID();
        }
    }
    const float height = ImGui::GetWindowSize().y;
    ImGui::End();
    return height + Px(8);
}

void DrawPorts(App& app, const fs::path& file) {
    const auto found = std::ranges::find(All().all, file, &PortsOfOne::file);
    if (ImGui::IsWindowAppearing()) All().number.clear(), All().problem.clear();
    if (found == All().all.end()) return Wrapped("No terminal of this window was in the container yet. Open one, and its ports come here.", color::kText);
    PortsOfOne& one = *found;
    if (one.isOver) {
        Wrapped("The ports do not come here. " + one.problem, color::kRed);
        ImGui::Spacing();
        if (TextButton(icon::kPlug, "Connect Again") && MayAct(app)) Connect(one);
        return;
    }
    if (!one.isReady) Wrapped("Connecting to the container...", color::kMuted);
    if (one.list.empty() && one.isReady) Wrapped("No port is open in it. One that a server opens comes here by itself.", color::kText);
    if (!one.list.empty()) DrawList(app, one);
    ImGui::Spacing();
    DrawAdd(app, one);
    ImGui::Spacing();
    Wrapped("Only programs on this PC reach these ports. A server in the container does not hear when a file of this PC changes: let it look again by itself, with CHOKIDAR_USEPOLLING=true and the like.", color::kMuted);
}

std::string PortsState() {
    Json ports = Json::array(), notices = Json::array();
    for (const PortsOfOne& one : All().all) {
        for (const ContainerPort& each : one.list) ports.push_back({{"container", one.name}, {"inside", each.inside}, {"here", each.here}, {"label", each.label}, {"listens", each.isInside}, {"problem", each.problem}});
        for (const PortNotice& each : one.notices)
            if (const ContainerPort* port = Find(one, each.inside)) notices.push_back(NewsOf(one, *port));
    }
    const bool isReady = std::ranges::any_of(All().all, &PortsOfOne::isReady), isOver = std::ranges::any_of(All().all, &PortsOfOne::isOver);
    const auto text = [](const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); };
    return std::format("\"ports\":{},\"portsReady\":{},\"portsOver\":{},\"portNotices\":{},\"portOpened\":{},\"portWrong\":{}", text(ports), isReady, isOver, text(notices), Quoted(All().opened), Quoted(All().problem));
}

} // namespace next
