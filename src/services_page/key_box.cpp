#include "services_page/key_box.h"
#include "app/app.h"
#include "platform/crash_report.h"
#include "platform/secret_text.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/secret_field.h"
#include "ui/widgets.h"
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

constexpr const char* kTitle = "Key of a service";

/// Without the spaces and the ends of line around it, which come with a text that was copied.
std::string_view Trimmed(std::string_view text) {
    constexpr std::string_view kSpace = " \t\r\n";
    const size_t from = text.find_first_not_of(kSpace);
    return from == std::string_view::npos ? std::string_view() : text.substr(from, text.find_last_not_of(kSpace) - from + 1);
}

} // namespace

ServiceKeyBox::ServiceKeyBox() = default;
ServiceKeyBox::~ServiceKeyBox() {
    if (m_typed) SecureZeroMemory(m_typed->data(), m_typed->size());
}

void ServiceKeyBox::Ask(std::string service, std::string name) {
    m_service = std::move(service), m_name = std::move(name);
    m_typed = std::make_unique<Typed>();
    m_typed->fill('\0');
    m_said = std::make_shared<Said>();
    m_takesFocus = true;
}

void ServiceKeyBox::Wipe() {
    SecureZeroMemory(m_typed->data(), m_typed->size());
    WipeField(m_field);
}

void ServiceKeyBox::Close() {
    Wipe();
    ClearInCrash(0, nullptr, 0);
    m_typed.reset(), m_said.reset();
}

void ServiceKeyBox::Send(App& app) {
    const std::string_view key = Trimmed(m_typed->data());
    m_takesFocus = true;
    if (key.empty()) return void(m_said->problem = "Type the key");
    Wiped open;
    open.text = key;
    const std::string sealed = Seal(open);
    if (sealed.empty()) return void(m_said->problem = "Windows could not encrypt the key, so it was not sent");
    m_said->isWaiting = true, m_said->problem.clear();
    // Without the host, the program of the conversations with other models keeps that key, in the same file.
    if ((m_service == kOpenRouterAccount || m_service == kRouterAccount) && !GetSettings().On("host.enabled"))
        return app.chat.shared.others.SetKey(m_service, HexOf(sealed), [said = m_said](const std::string& problem) { said->isWaiting = false, said->isDone = problem.empty(), said->problem = problem; });
    app.link.Ask("services.key", {{"service", m_service}, {"sealed", HexOf(sealed)}}, [said = m_said](const Json&, const std::string& problem) {
        said->isWaiting = false, said->isDone = problem.empty(), said->problem = problem;
    });
}

void ServiceKeyBox::Draw(App& app) {
    if (!IsOpen()) return;
    if (app.ssh.IsAsking()) return Close(); // only one secret is typed at a time, and a push waits for that one
    ClearInCrash(0, m_typed->data(), m_typed->size());
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(520), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool closes = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("Key of %s", m_name.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
        ImGui::TextWrapped("Windows encrypts it for your user. It goes only to the addresses of this service, and no session and no project sees it.");
        ImGui::PopStyleColor();
        if (!m_said->problem.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
            ImGui::TextWrapped("%s", m_said->problem.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        const bool isWaiting = m_said->isWaiting;
        ImGui::BeginDisabled(isWaiting);
        if (m_takesFocus && !isWaiting) ImGui::SetKeyboardFocusHere(), m_takesFocus = false;
        ImGui::SetNextItemWidth(-1);
        const bool isEntered = ImGui::InputText("##service-key", m_typed->data(), m_typed->size(), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_NoUndoRedo | ImGuiInputTextFlags_Password);
        m_field = ImGui::GetItemID();
        if (const ImGuiInputTextState& state = GImGui->InputTextState; state.ID == m_field) ClearInCrash(1, state.TextA.Data, static_cast<size_t>(state.TextA.Capacity));
        ImGui::Spacing();
        const bool isSent = TextButton(icon::kKey, "Keep", true) || isEntered;
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool isCancelled = TextButton(icon::kX, "Cancel") || (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape, false));
        closes = isCancelled || m_said->isDone;
        if (!closes && isSent && !isWaiting) Send(app);
        if (closes) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (closes) Close();
}

} // namespace next
