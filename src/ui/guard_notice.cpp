#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "platform/guard.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>

namespace next {

void DrawGuardNotice(App& app) {
    constexpr size_t kMostShown = 3;
    std::vector<GuardNotice> notices = GetGuard().Unread();
    if (notices.empty()) return;
    notices.erase(notices.begin(), notices.end() - static_cast<std::ptrdiff_t>(std::min(notices.size(), kMostShown)));
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::min(Px(620), viewport->Size.x * 0.8f);
    // On the left, because the short messages come on the right.
    ImGui::SetNextWindowPos({viewport->Pos.x + Px(56), viewport->Pos.y + viewport->Size.y - Px(44)}, ImGuiCond_Always, {0, 1});
    ImGui::SetNextWindowSize({width, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kSurface);
    // The person may be typing, so it takes neither the keyboard nor the screen, and it stays until somebody read it.
    ImGui::Begin("##guard", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    Tinted(Labeled(icon::kTriangleAlert, "The computer had too little left").c_str(), color::kGold);
    ImGui::Spacing();
    for (const GuardNotice& each : notices) {
        ImGui::TextWrapped("%s", each.text.c_str());
        NameItem(each.text);
        ImGui::Spacing();
    }
    if (TextButton(icon::kX, "Close the notice")) GetGuard().CloseNotices();
    ImGui::SameLine();
    if (TextButton(icon::kSettings, "Limits of the agents")) RunCommand(app, "tools.settings");
    ImGui::End();
}

} // namespace next
