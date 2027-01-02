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

/// Between a text and its buttons.
void Gap() { ImGui::Dummy({0, Px(4)}); }

void Point(const char* text) {
    Muted("•");
    ImGui::SameLine();
    Wrapped(text, color::kMuted);
}

void Heading(const char* text) {
    Gap();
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

void PhoneLink::TurnOn() {
    GetSettings().layers.editor["host.enabled"] = true;
    GetSettings().layers.editor["phone.enabled"] = true;
}

void PhoneLink::DrawOff() {
    Wrapped("Follow your agents from your phone: see each step they take, answer their questions and send them messages.");
    ImGui::Spacing();
    Point("Only your own devices can open it, through Tailscale, which is free. It is not on the internet.");
    Point("Nobody sees anything until you allow their device here, not even other people in your network.");
    Point("A connected phone can approve commands on this computer. Keep a screen lock on it.");
    Gap();
    if (TextButton(icon::kPower, "Turn it on", true) && MayPress()) TurnOn(), m_nextLook = 0;
}

void PhoneLink::DrawAddress(App& app, const Json& net) {
    const std::string address = TextOf(net, "address"), problem = TextOf(net, "problem"), link = TextOf(net, "link");
    const bool isShared = FlagOf(net, "isShared"), isChanging = FlagOf(net, "isChanging");
    Heading("1. Your network");
    if (isShared) {
        Wrapped("Open this address on your phone:", color::kMuted);
        Wrapped(address, color::kGreen);
        Gap();
        if (TextButton(icon::kCopy, "Copy address")) ImGui::SetClipboardText(address.c_str());
        ImGui::SameLine();
        if (TextButton(icon::kPower, "Stop sharing")) Press(app, "phone.share", {{"isOn", false}});
        return;
    }
    if (address.empty() && problem.empty()) return Muted("Looking for Tailscale...");
    if (!problem.empty()) Wrapped(problem, color::kGold);
    Gap();
    if (!FlagOf(net, "isInstalled")) {
        if (TextButton(icon::kExternalLink, "Get Tailscale") && MayPress()) OpenLink(app, kDownload);
        return;
    }
    if (problem.empty()) Wrapped(std::format("Tailscale is ready, signed in as {}. Share the page so that your other devices can open it.", TextOf(net, "login")), color::kMuted);
    if (!link.empty()) {
        if (TextButton(icon::kExternalLink, "Open Tailscale") && MayPress()) OpenLink(app, link);
        ImGui::SameLine();
    }
    const bool canStart = FlagOf(net, "canStart");
    ImGui::BeginDisabled(isChanging || (address.empty() && !canStart));
    if (TextButton(icon::kPlug, isChanging ? "Asking Tailscale..." : canStart ? "Turn on Tailscale and share" : "Share with my devices", link.empty())) Press(app, "phone.share", {{"isOn", true}});
    ImGui::EndDisabled();
}

void PhoneLink::DrawAsks(App& app, const Json& asks) {
    const std::string name = TextOf(asks, "name"), login = TextOf(asks, "login");
    Heading("2. Allow this device?");
    Wrapped(std::format("{} ({}) wants to connect. It will see your agents, and can approve commands and send messages.", name.empty() ? "A browser" : name, login.empty() ? "on this computer" : login), color::kGold);
    Gap();
    if (TextButton(icon::kCheck, "Allow", true)) Press(app, "phone.allow", {{"isAllowed", true}});
    ImGui::SameLine();
    if (TextButton(icon::kX, "No")) Press(app, "phone.allow", {{"isAllowed", false}});
}

void PhoneLink::DrawCode(App& app, const std::string& address, bool isShared) {
    Heading("2. Connect a phone");
    const std::string code = TextOf(m_said->state, "code");
    if (code.empty()) {
        Wrapped(isShared ? "Install Tailscale on the phone and sign in with the same account. Then make a code." : "Share the page first, in step 1.", color::kMuted);
        Gap();
        if (TextButton(icon::kPlus, "New code", isShared)) Press(app, "phone.code", Json::object());
        return;
    }
    // Without Tailscale the address is only of this computer, where no phone comes.
    const std::string text = isShared ? address + "#code=" + code : "";
    if (std::exchange(m_pictured, text) != text) m_picture = QrCodeOf(text);
    if (isShared && m_picture.size) Wrapped("Scan this with the phone's camera, or open the address and type the code:"), DrawPicture(m_picture);
    else Wrapped("Open the page and type this code:");
    PushText(GetFonts().bold, metric::kTitleText);
    ImGui::TextUnformatted((code.substr(0, 4) + " " + code.substr(4)).c_str());
    ImGui::PopFont();
    NameItem("Code to type");
    Muted(std::format("Works once, for {} more min. Then press Allow here.", (static_cast<int>(NumberOf(m_said->state, "codeLeft")) + 59) / 60).c_str());
}

void PhoneLink::DrawDevices(App& app, const Json& devices) {
    if (!devices.is_array() || devices.empty()) return;
    Heading("Connected devices");
    for (const Json& each : devices) {
        const std::string id = TextOf(each, "id"), login = TextOf(each, "login");
        ImGui::PushID(id.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(TextOf(each, "name").c_str());
        ImGui::SameLine();
        Muted(std::format("{}, last seen {}", login.empty() ? "this computer" : login, Day(static_cast<int64_t>(NumberOf(each, "seen")))).c_str());
        Tooltip(std::format("Connected on {}", Day(static_cast<int64_t>(NumberOf(each, "paired")))).c_str());
        ImGui::SameLine();
        if (TextButton(icon::kTrash2, "Remove") && MayPress()) app.link.Ask("phone.forget", {{"id", id}}, [this](const Json&, const std::string& problem) { m_said->problem = problem, m_nextLook = 0; });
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
        // The buttons below go on in the row of the last one.
        bool hasRow = false;
        ImGui::BeginDisabled(!MayPress() || m_said->isWaiting);
        if (!settings.On("remote.enabled")) {
            Wrapped("Turn on the setting \"Let other programs control the editor\" first. The page needs it to see what the agents do.", color::kGold);
        } else if (!isOn) {
            DrawOff();
            hasRow = true;
        } else if (Look(app); app.link.Now() == HostLink::State::Stopped) {
            Wrapped(app.link.Problem(), color::kGold);
        } else if (!m_said->state.is_object() || !FlagOf(m_said->state, "isOn")) {
            Muted("Starting...");
        } else if (const std::string problem = TextOf(m_said->state, "problem"); !problem.empty()) {
            Wrapped(problem, color::kGold);
        } else {
            const Json& net = PartOf(m_said->state, "tailscale");
            const int port = static_cast<int>(NumberOf(m_said->state, "port"));
            const std::string local = std::format("http://127.0.0.1:{}/", port);
            DrawAddress(app, net);
            if (const Json& asks = PartOf(m_said->state, "asks"); asks.is_object()) DrawAsks(app, asks);
            else DrawCode(app, TextOf(net, "address"), FlagOf(net, "isShared"));
            DrawDevices(app, PartOf(m_said->state, "devices"));
            Gap();
            ImGui::Separator();
            Gap();
            if (TextButton(icon::kExternalLink, "Open on this computer") && MayPress()) OpenLink(app, local);
            Tooltip("This browser needs a code too");
            hasRow = true;
        }
        ImGui::EndDisabled();
        if (hasRow) ImGui::SameLine();
        else Gap();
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
