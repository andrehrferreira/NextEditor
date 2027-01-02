#pragma once
#include "bar/bar_state.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include <imgui.h>
#include <string>

namespace next {

/// Text of the bar at 100 percent, in pixels. Nothing in it is smaller.
inline constexpr float kBarText = 16;
inline constexpr float kDot = 5;

/// How the frame that is being drawn comes out.
BarLook& FrameLook();
/// Each text of the bar goes through here, so that the checks know how well it can be read.
void Note(ImU32 text, ImU32 behind);
void Write(const std::string& text, ImU32 color, ImU32 behind = color::kPanel);
/// A text on one line, cut with an ellipsis where the next thing begins.
void OneLine(ImVec2 at, float end, const std::string& text, ImU32 color, ImU32 behind);

/// A block with a line around it, for what waits for the person.
template <typename Content>
void Block(const char* id, ImU32 edge, Content content) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
    ImGui::PushStyleColor(ImGuiCol_Border, edge);
    ImGui::PushStyleColor(ImGuiCol_Button, color::kSelection); // the usual one is the colour of the block
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kCorner));
    if (ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding)) content();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
}

/// The dot of the microphone with its word. A press on it mutes, and hears again. It ends before `end`.
void DrawMicrophone(const BarState& state, float end, const BarAct& act);
/// What the voice needs and is not on this computer, with one button that brings it.
void DrawVoiceFiles(const BarState::VoiceFiles& files, const std::string& microphone, const BarAct& act);

} // namespace next
