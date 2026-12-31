#include "ui/register_offer.h"
#include "app/app.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <imgui.h>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr const char* kSource = "Windows";
/// Another window may have done it meanwhile.
constexpr double kLookEvery = 2;

/// Order of the options of "windows.register".
enum class When { Ask, Never };

} // namespace

void RegisterOffer::Update(App& app) {
    if (const std::optional<std::string> problem = m_registering.Take()) {
        if (problem->empty()) app.Notify(LogLevel::Info, kSource, "Open a new terminal to use the command \"next\". The menu of the Explorer has \"Open with NextEditor\" now");
        else app.Notify(LogLevel::Error, kSource, "Windows did not accept it: " + *problem);
    }
    if (!m_registration || static_cast<When>(GetSettings().Choice("windows.register")) == When::Never) return void(m_isAsking = false);
    if (const double now = ImGui::GetTime(); now >= m_nextLook) {
        m_nextLook = now + kLookEvery;
        m_isAsking = !IsRegistered(*m_registration);
        if (m_isAsking) return;
        // The person said yes to an editor that had no workspaces yet.
        if (!OpensWorkspaces(m_registration->classes)) {
            const std::string problem = RegisterWorkspaces(m_registration->icon, m_registration->classes);
            app.Log(problem.empty() ? LogLevel::Info : LogLevel::Warning, kSource, problem.empty() ? "A double click on a .next-workspace opens its project now" : "The type of .next-workspace was not accepted: " + problem);
        }
        m_registration.reset();
    }
}

void RegisterOffer::DrawQuestion(App& app) {
    constexpr const char* kTitle = "Open NextEditor from a terminal";
    if (!m_isAsking && ImGui::IsPopupOpen(kTitle)) return ImGui::ClosePopupToLevel(0, true); // another window did it
    if (!ImGui::IsPopupOpen(kTitle)) {
        // Only the window in front asks, and any other question goes first.
        if (!m_isAsking || !(app.host.IsHidden() || app.host.IsInUse()) || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
        ImGui::OpenPopup(kTitle);
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(500), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("%s", "Windows does not know the command \"next\" yet. With it, \"next .\" in any terminal opens the folder of that terminal. The menu of the Explorer gets \"Open with NextEditor\" for files and folders too, and a double click on a .next-workspace opens its project.");
        ImGui::Spacing();
        ImGui::PushTextWrapPos();
        Muted("Only for your user, and \"next --unregister\" takes it back.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        bool isDone = ImGui::Shortcut(ImGuiKey_Escape);
        if (TextButton(icon::kCheck, "Register", true)) m_registering.Start([registration = *m_registration] { return Register(registration); }), isDone = true;
        ImGui::SameLine();
        if (TextButton(icon::kX, "Not now")) isDone = true;
        ImGui::SameLine();
        if (TextButton(icon::kX, "Do not ask again")) GetSettings().layers.editor["windows.register"] = std::string("Never"), isDone = true;
        if (isDone) m_registration.reset(), m_isAsking = false, ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace next
