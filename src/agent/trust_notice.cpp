#include "agent/assistant.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <imgui.h>

namespace next {

/// In a corner and not over the work: it can come at any moment, because another window asked for it.
void Assistant::DrawTrust(App& app) {
    if (m_trustQuestions.empty()) return;
    const TrustQuestion question = m_trustQuestions.front(); // the buttons take it out of the list
    constexpr float kWidth = 420, kFromEdge = 16;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({viewport->Pos.x + viewport->Size.x - Px(kFromEdge), viewport->Pos.y + Px(metric::kTitleBar + kFromEdge)}, ImGuiCond_Always, {1, 0});
    ImGui::SetNextWindowSize({Px(kWidth), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kSurface);
    ImGui::Begin(kTrustNotice, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNavFocus);
    ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
    ImGui::TextWrapped("Do you trust %s?", question.folder.c_str());
    ImGui::PopStyleColor();
    ImGui::TextWrapped("%s", question.why.c_str());
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
    ImGui::TextWrapped("With your yes, its conversations and those of your other trusted folders can send messages to each other, its settings of Claude Code can start programs, and language servers such as clangd read its code. Say it only when you know where its files come from.");
    ImGui::PopStyleColor();
    ImGui::Spacing();
    // Only the person decides, so the buttons are off while an agent has the mouse.
    const bool isOff = IsAgentInput();
    ImGui::BeginDisabled(isOff);
    const bool isTrusted = TextButton(icon::kCheck, "Trust this folder", !isOff);
    ImGui::SameLine();
    const bool isLeft = TextButton(icon::kX, "Not now");
    ImGui::EndDisabled();
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (isOff || (!isTrusted && !isLeft)) return;
    if (isTrusted) Trust(PathFrom(question.folder)), app.Log(LogLevel::Info, "Agent", "The person trusts " + question.folder + " now");
    else m_notNow.insert(question.folder);
    m_trustQuestions.erase(m_trustQuestions.begin());
}

} // namespace next
