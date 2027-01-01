#include "phone_page/phone_link.h"
#include "agent/claude_link.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/host.h"
#include "services_page/key_import.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <utility>

namespace next {
namespace {

constexpr const char* kTitle = "See your agents on the phone";
constexpr const char* kDownload = "https://tailscale.com/download";
constexpr double kLookEvery = 1;
constexpr int kLightEdge = 4; // squares around a QR code

void Wrapped(const std::string& text, ImU32 tint = color::kText) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

void Heading(const char* text) {
    ImGui::Spacing();
    PushText(GetFonts().bold, metric::kText);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

std::string Day(int64_t time) { return std::format("{:%Y-%m-%d}", std::chrono::floor<std::chrono::days>(std::chrono::sys_seconds(std::chrono::seconds(time)))); }

void DrawPicture(const QrCode& code) {
    const float square = std::max(2.0f, std::floor(Px(4)));
    const float side = square * static_cast<float>(code.size + 2 * kLightEdge);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    // Black on white whatever the theme is, because not every camera reads it the other way around.
    draw.AddRectFilled(from, {from.x + side, from.y + side}, IM_COL32_WHITE);
    for (int y = 0; y < code.size; ++y)
        for (int x = 0; x < code.size; ++x) {
            const ImVec2 at{from.x + square * static_cast<float>(x + kLightEdge), from.y + square * static_cast<float>(y + kLightEdge)};
            if (code.IsDark(x, y)) draw.AddRectFilled(at, {at.x + square, at.y + square}, IM_COL32_BLACK);
        }
    ImGui::Dummy({side, side});
    NameItem("Code for the camera");
}

} // namespace

bool PhoneLink::MayPress() const { return !IsAgentInput() && !isDriven; }

bool PhoneLink::TakePress(const std::string& number) {
    if (number.empty() || number != m_said->press) return false;
    m_said->press.clear();
    return true;
}

void PhoneLink::Look(App& app) {
    if (m_said->isLooking || ImGui::GetTime() < m_nextLook) return;
    m_nextLook = ImGui::GetTime() + kLookEvery, m_said->isLooking = true;
    app.link.Ask("phone.state", Json::object(), [said = m_said](const Json& state, const std::string& problem) {
        said->isLooking = false;
        said->state = problem.empty() ? state : Json();
    });
}

void PhoneLink::Press(App& app, const char* method, Json parameters) {
    if (!MayPress()) return;
    m_said->press = NewPress(), m_said->isWaiting = true, m_said->problem.clear();
    parameters["press"] = m_said->press;
    app.link.Ask(method, std::move(parameters), [this, said = m_said](const Json&, const std::string& problem) {
        said->press.clear(), said->isWaiting = false, said->problem = problem;
        m_nextLook = 0;
    });
}

void PhoneLink::DrawOff() {
    Wrapped("A page shows each open editor and what its agents do. From the phone you can answer their questions and write to them.");
    ImGui::Spacing();
    Wrapped("Nothing goes to the internet: only this computer listens, and Tailscale, a free program, brings the page to your own devices. Each phone needs a code and your yes here. Whoever holds a connected phone can let an agent run commands on this computer, so lock it.", color::kMuted);
    ImGui::Spacing();
    if (TextButton(icon::kPower, "Turn it on", true) && MayPress()) {
        GetSettings().layers.editor["host.enabled"] = true;
        GetSettings().layers.editor["phone.enabled"] = true;
        m_nextLook = 0;
    }
}

void PhoneLink::DrawAddress(App& app, const Json& net) {
    const std::string address = TextOf(net, "address"), problem = TextOf(net, "problem"), link = TextOf(net, "link");
    const bool isShared = FlagOf(net, "isShared"), isChanging = FlagOf(net, "isChanging");
    Heading("1. Your network");
    if (isShared) {
        Wrapped("Your devices in Tailscale reach the page at", color::kMuted);
        Wrapped(address, color::kGreen);
        if (TextButton(icon::kCopy, "Copy the address")) ImGui::SetClipboardText(address.c_str());
        ImGui::SameLine();
        if (TextButton(icon::kPower, "Stop giving it")) Press(app, "phone.share", {{"isOn", false}});
        return;
    }
    if (address.empty() && problem.empty()) return Muted("Looking for Tailscale...");
    if (!problem.empty()) Wrapped(problem, color::kGold);
    if (!FlagOf(net, "isInstalled")) {
        if (TextButton(icon::kExternalLink, "Get Tailscale") && MayPress()) OpenLink(app, kDownload);
        return;
    }
    if (problem.empty()) Wrapped(std::format("Tailscale is here, for {}. With a press it gives the page to your other devices, and to nobody else.", TextOf(net, "login")), color::kMuted);
    if (!link.empty()) {
        if (TextButton(icon::kExternalLink, "Open the page of Tailscale") && MayPress()) OpenLink(app, link);
        ImGui::SameLine();
    }
    ImGui::BeginDisabled(isChanging || address.empty());
    if (TextButton(icon::kPlug, isChanging ? "Asking Tailscale..." : "Give the page to my devices", link.empty())) Press(app, "phone.share", {{"isOn", true}});
    ImGui::EndDisabled();
}

void PhoneLink::DrawAsks(App& app, const Json& asks) {
    const std::string name = TextOf(asks, "name"), login = TextOf(asks, "login");
    Heading("2. A device wants to connect");
    Wrapped(std::format("{} {} has the code. May it see your agents, answer their questions and write to them?", name.empty() ? "A browser" : name, login.empty() ? "on this computer" : "of " + login), color::kGold);
    if (TextButton(icon::kCheck, "Allow", true)) Press(app, "phone.allow", {{"isAllowed", true}});
    ImGui::SameLine();
    if (TextButton(icon::kX, "No")) Press(app, "phone.allow", {{"isAllowed", false}});
}

void PhoneLink::DrawCode(App& app, const std::string& address, bool canPair) {
    Heading("2. A phone");
    const std::string code = TextOf(m_said->state, "code");
    if (code.empty()) {
        Wrapped("Tailscale has to be on the phone too, with the same account.", color::kMuted);
        ImGui::BeginDisabled(!canPair);
        if (TextButton(icon::kPlus, "New code", canPair)) Press(app, "phone.code", Json::object());
        ImGui::EndDisabled();
        return;
    }
    const std::string text = address + "#code=" + code;
    if (std::exchange(m_pictured, text) != text) m_picture = QrCodeOf(text);
    if (m_picture.size) Wrapped("Point the camera of the phone here, or open the address and write the code."), DrawPicture(m_picture);
    else Wrapped("Open the address on the phone and write the code.");
    PushText(GetFonts().bold, metric::kTitleText);
    ImGui::TextUnformatted((code.substr(0, 4) + " " + code.substr(4)).c_str());
    ImGui::PopFont();
    Muted(std::format("It counts once, for {} more minutes. You say yes here after that.", (static_cast<int>(NumberOf(m_said->state, "codeLeft")) + 59) / 60).c_str());
}

void PhoneLink::DrawDevices(App& app, const Json& devices) {
    if (!devices.is_array() || devices.empty()) return;
    Heading("Connected");
    for (const Json& each : devices) {
        const std::string id = TextOf(each, "id"), login = TextOf(each, "login");
        ImGui::PushID(id.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(TextOf(each, "name").c_str());
        ImGui::SameLine();
        Muted(std::format("{}, last seen {}", login.empty() ? "this computer" : login, Day(static_cast<int64_t>(NumberOf(each, "seen")))).c_str());
        Tooltip(std::format("Connected on {}", Day(static_cast<int64_t>(NumberOf(each, "paired")))).c_str());
        ImGui::SameLine();
        if (TextButton(icon::kTrash2, "Take away") && MayPress()) app.link.Ask("phone.forget", {{"id", id}}, [this](const Json&, const std::string& problem) { m_said->problem = problem, m_nextLook = 0; });
        ImGui::PopID();
    }
}

void PhoneLink::Draw(App& app) {
    if (std::exchange(m_opens, false)) ImGui::OpenPopup(kTitle), m_nextLook = 0, m_said->problem.clear();
    if (!ImGui::IsPopupOpen(kTitle)) return;
    const ImVec2 window = ImGui::GetMainViewport()->Size;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSizeConstraints({Px(520), 0}, {Px(520), window.y - Px(40)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        const Settings& settings = GetSettings();
        const bool isOn = settings.On("phone.enabled") && settings.On("host.enabled");
        if (!m_said->problem.empty()) Wrapped(m_said->problem, color::kGold);
        ImGui::BeginDisabled(!MayPress() || m_said->isWaiting);
        if (!settings.On("remote.enabled")) {
            Wrapped("This needs the setting \"Let other programs control the editor\". With it off, the page cannot ask this window what its agents do.", color::kGold);
        } else if (!isOn) {
            DrawOff();
        } else if (Look(app); app.link.Now() == HostLink::State::Stopped) {
            Wrapped(app.link.Problem(), color::kGold);
        } else if (!m_said->state.is_object() || !FlagOf(m_said->state, "isOn")) {
            Muted("Starting...");
        } else if (const std::string problem = TextOf(m_said->state, "problem"); !problem.empty()) {
            Wrapped(problem, color::kGold);
        } else {
            const Json& net = PartOf(m_said->state, "tailscale");
            const int port = static_cast<int>(NumberOf(m_said->state, "port"));
            const bool isShared = FlagOf(net, "isShared");
            const std::string local = std::format("http://127.0.0.1:{}/", port);
            DrawAddress(app, net);
            if (const Json& asks = PartOf(m_said->state, "asks"); asks.is_object()) DrawAsks(app, asks);
            else DrawCode(app, isShared ? TextOf(net, "address") : local, port != 0);
            DrawDevices(app, PartOf(m_said->state, "devices"));
            ImGui::Spacing();
            if (TextButton(icon::kExternalLink, "Open it on this computer") && MayPress()) OpenLink(app, local);
            Tooltip("It needs a code too");
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
        if (isOn) {
            ImGui::BeginDisabled(!MayPress());
            if (TextButton(icon::kPower, "Turn it off")) GetSettings().layers.editor["phone.enabled"] = false;
            ImGui::EndDisabled();
            ImGui::SameLine();
        }
        if (TextButton(icon::kX, "Close") || ImGui::Shortcut(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace next
