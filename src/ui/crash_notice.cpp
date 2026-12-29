#include "app/app.h"
#include "app/commands.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "app/panels.h"
#include "ui/widgets.h"

namespace next {

void DrawCrashNotice(App& app) {
    if (!app.crash) return;
    constexpr const char* kTitle = "The editor did not close well the last time";
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(620), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool keep = true;
    if (ImGui::BeginPopupModal(kTitle, &keep, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("%s", app.crash->what.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
        ImGui::TextWrapped("%s", app.crash->where.c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
        Muted("The report has what was running, the log and what Windows says. It stays on this computer.");
        ImGui::Spacing();
        if (TextButton(icon::kFolderOpen, "Open the report", true)) app.host.OpenFolder(app.crash->folder);
        ImGui::SameLine();
        keep &= !TextButton(icon::kX, "Close") && !ImGui::Shortcut(ImGuiKey_Escape);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (!keep) app.crash.reset();
}

} // namespace next
