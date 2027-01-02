#include "bar/bar_parts.h"
#include <algorithm>
#include <cmath>
#include <imgui_internal.h>

namespace next {
namespace {

/// Of a part of a colour, by the rule of WCAG 2.
float Light(ImU32 color) {
    const auto part = [&](int shift) {
        const float value = static_cast<float>(color >> shift & 0xFF) / 255;
        return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * part(IM_COL32_R_SHIFT) + 0.7152f * part(IM_COL32_G_SHIFT) + 0.0722f * part(IM_COL32_B_SHIFT);
}

} // namespace

BarLook& FrameLook() {
    static BarLook look;
    return look;
}

void Note(ImU32 text, ImU32 behind) {
    const float one = Light(text) + 0.05f, other = Light(behind) + 0.05f;
    FrameLook().lowestContrast = std::min(FrameLook().lowestContrast, std::max(one, other) / std::min(one, other));
    FrameLook().smallestText = std::min(FrameLook().smallestText, ImGui::GetFontSize() * Px(kBarText) / TextPx(kBarText));
}

void Write(const std::string& text, ImU32 color, ImU32 behind) {
    Note(color, behind);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void OneLine(ImVec2 at, float end, const std::string& text, ImU32 color, ImU32 behind) {
    if (at.x >= end) return;
    Note(color, behind);
    ImGui::PushClipRect(at, {end, at.y + ImGui::GetTextLineHeight()}, true);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), at, {end, at.y + size.y}, end, text.c_str(), nullptr, &size);
    ImGui::PopStyleColor();
    ImGui::PopClipRect();
}

} // namespace next
