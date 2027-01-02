#include "team_page/team_secrets.h"
#include "app/app.h"
#include "platform/crash_report.h"
#include "platform/host.h"
#include "platform/secret_text.h"
#include "ui/icons.h"
#include "ui/secret_field.h"
#include "ui/widgets.h"
#include <algorithm>
#include <ctime>
#include <optional>
#ifdef _WIN32
#include <windows.h>
#else
#include <cstring>
#endif

#include <imgui_internal.h>

namespace next {
namespace {

#ifndef _WIN32
inline void SecureZeroMemory(void* ptr, size_t size) {
    if (ptr && size) ::explicit_bzero(ptr, size);
}
#endif

constexpr float kWidth = 560;

/// Without the spaces and the ends of line around it, which come with a text that was copied.
std::string_view Trimmed(std::string_view text) {
    constexpr std::string_view kSpace = " \t\r\n";
    const size_t from = text.find_first_not_of(kSpace);
    return from == std::string_view::npos ? std::string_view() : text.substr(from, text.find_last_not_of(kSpace) - from + 1);
}

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

std::string DayAndHour(int64_t time) {
    const std::time_t seconds = time;
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &seconds);
#else
    ::localtime_r(&seconds, &parts);
#endif
    char text[32] = {};
    std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", &parts);
    return text;
}

} // namespace

TeamSecrets::TeamSecrets() = default;
TeamSecrets::~TeamSecrets() {
    if (m_typed) SecureZeroMemory(m_typed->data(), m_typed->size());
}

std::string TeamSecrets::Title() const {
    if (m_box == Box::Password) return "Password of the server";
    if (m_box == Box::Code) return "Code of the team";
    return m_box == Box::Show ? "Code for a new member" : "";
}

void TeamSecrets::Open(App& app, Box box) {
    m_box = box, m_takesFocus = true, m_counts = m_isCopied = m_isDone = false;
    app.team.Say("");
    if (box == Box::Show) return;
    m_typed = std::make_unique<Typed>();
    m_typed->fill('\0');
}

void TeamSecrets::AskPassword(App& app, std::string server, std::string name) {
    if (!app.team.MayPress()) return;
    m_server = std::move(server), m_name = std::move(name);
    Open(app, Box::Password);
}

void TeamSecrets::AskCode(App& app, std::string name) {
    if (!app.team.MayPress()) return;
    m_name = std::move(name);
    Open(app, Box::Code);
}

void TeamSecrets::ShowCode(App& app) {
    if (!app.team.MayPress()) return;
    Open(app, Box::Show);
    if (app.team.Board()["code"].is_null()) MakeCode(app);
    else TakeCode(app);
}

void TeamSecrets::Wipe() {
    SecureZeroMemory(m_typed->data(), m_typed->size());
    WipeField(m_field);
}

void TeamSecrets::Close(App& app) {
    if (m_typed) Wipe();
    ClearInCrash(1, nullptr, 0);
    Hide(), m_typed.reset();
    m_box = Box::None;
    if (!app.team.IsWaiting()) app.team.Say(""); // or the page would go on with what was said here
}

void TeamSecrets::Hide() {
    ClearInCrash(0, nullptr, 0);
    m_shown.reset();
}

void TeamSecrets::Send(App& app) {
    const bool isPassword = m_box == Box::Password;
    const std::string_view typed = Trimmed(m_typed->data());
    m_takesFocus = true;
    if (typed.empty()) return app.team.Say(isPassword ? "Type the password" : "Type the code");
    Wiped open;
    open.text = typed;
    const std::string sealed = Seal(open);
    if (sealed.empty()) return app.team.Say("Windows could not encrypt it, so it was not sent");
    m_stateBefore = app.team.Board().value("state", "");
    Json given{{"name", m_name}, {"sealed", HexOf(sealed)}};
    if (isPassword) given["server"] = m_server;
    app.team.Press(app, isPassword ? "team.make" : "team.enter", std::move(given), [this](const Json&) { m_isDone = true; });
}

void TeamSecrets::MakeCode(App& app) {
    Hide(), m_isCopied = false;
    // The code comes only as the answer to a press of its own.
    app.team.Press(app, "team.new-code", Json::object(), [this, &app](const Json&) {
        if (m_box == Box::Show) TakeCode(app);
    });
}

void TeamSecrets::TakeCode(App& app) {
    Hide();
    m_shown = std::make_shared<Wiped>(), m_counts = m_isCopied = false;
    app.team.Press(app, "team.code", Json::object(), [&app, shown = std::weak_ptr(m_shown)](const Json& answer) {
        const auto code = shown.lock();
        if (!code) return;
        const std::optional<std::string> sealed = FromHex(answer.value("sealed", ""));
        if (!sealed || !Unseal(*sealed, *code)) app.team.Say("Windows could not open the code");
    });
}

bool TeamSecrets::DrawTyped(App& app) {
    const TeamDesk& team = app.team;
    const bool isPassword = m_box == Box::Password, isWaiting = team.IsWaiting();
    Wrapped(isPassword ? "It goes only to the server, encrypted, and is not kept." : "The code comes from who invites you, such as\nrelay.example.com/K7QM-4TZP-9XWD-2HNC.", color::kMuted);
    if (!team.Problem().empty()) Wrapped(team.Problem(), color::kGold);
    ImGui::Spacing();
    ImGui::BeginDisabled(isWaiting || !team.MayPress());
    if (m_takesFocus && !isWaiting) ImGui::SetKeyboardFocusHere(), m_takesFocus = false;
    ImGui::SetNextItemWidth(-1);
    const bool isEntered = ImGui::InputText("##team-secret", m_typed->data(), m_typed->size(), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_Password);
    m_field = ImGui::GetItemID();
    if (const ImGuiInputTextState& state = GImGui->InputTextState; state.ID == m_field) ClearInCrash(1, state.TextA.Data, static_cast<size_t>(state.TextA.Capacity));
    ImGui::Spacing();
    const bool isSent = TextButton(isPassword ? icon::kUsers : icon::kKey, isPassword ? "Make the network" : "Knock", true) || isEntered;
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TextButton(icon::kX, "Cancel") || (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))) return true;
    // The page shows the rest, also an error that comes later.
    const Json& board = team.Board();
    if (isWaiting && (board.value("state", "") != m_stateBefore || !board.value("busy", "").empty())) return true;
    if (isSent && !isWaiting) Send(app);
    return m_isDone;
}

bool TeamSecrets::DrawShown(App& app) {
    TeamDesk& team = app.team;
    const Json code = team.Board().value("code", Json());
    const bool isWaiting = team.IsWaiting(), isThere = m_shown && !m_shown->text.empty();
    if (isThere && code.is_object()) m_counts = true;
    if (isThere && m_counts && code.is_null()) Hide(), team.Say("This code does not count any more");
    if (!team.Problem().empty()) Wrapped(team.Problem(), color::kGold);
    if (m_shown && !m_shown->text.empty()) {
        ClearInCrash(0, m_shown->text.data(), m_shown->text.size());
        ImGui::Spacing();
        PushText(GetFonts().bold, metric::kHeading);
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(m_shown->text.c_str()); // which makes no copy of it
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
        ImGui::Spacing();
        Wrapped("It only lets somebody knock. It is good " + (code.is_object() ? "until " + DayAndHour(code.value("until", int64_t{0})) : "for 7 days") + ", and until somebody is taken out.", color::kMuted);
    } else {
        Wrapped(isWaiting ? "One moment..." : "There is no code on the screen.", color::kMuted);
    }
    ImGui::Spacing();
    const bool hasCode = m_shown && !m_shown->text.empty();
    ImGui::BeginDisabled(!team.MayPress() || isWaiting);
    ImGui::BeginDisabled(!hasCode);
    if (TextButton(m_isCopied ? icon::kCheck : icon::kCopy, m_isCopied ? "Copied" : "Copy", true)) {
        m_isCopied = app.host.CopySecret(m_shown->text);
        if (!m_isCopied) team.Say("Another program holds the clipboard. Press Copy once more");
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TextButton(icon::kRefreshCw, "New code")) MakeCode(app);
    Tooltip("The one of before stops to count");
    ImGui::SameLine();
    ImGui::BeginDisabled(!hasCode);
    if (TextButton(icon::kPower, "Stop this code")) Hide(), team.Press(app, "team.no-code", Json::object(), [this](const Json&) { m_isDone = true; });
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SameLine();
    return TextButton(icon::kX, "Close") || (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) || m_isDone;
}

void TeamSecrets::Draw(App& app) {
    if (!IsOpen()) return;
    if (app.ssh.IsAsking() || app.link.Now() != HostLink::State::On) return Close(app); // only one secret is on the screen at a time
    if (m_typed) ClearInCrash(0, m_typed->data(), m_typed->size());
    const std::string title = Title();
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({std::min(Px(kWidth), viewport->Size.x - Px(32)), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool closes = false;
    if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        closes = m_box == Box::Show ? DrawShown(app) : DrawTyped(app);
        if (closes) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (closes) Close(app);
}

} // namespace next
