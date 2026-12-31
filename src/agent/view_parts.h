#pragma once
#include "ui/widgets.h"
#include <cmath>
#include <format>
#include <string>

namespace next {

// Measures of the extension: messages with 20 around them and never wider than 680, the box of the message 16 from the edges.
constexpr float kSide = 16;
constexpr float kMostWide = 680;
/// The work has a column of its own from this width of the panel on, with this share of it.
constexpr float kWideFrom = 760;
constexpr float kWorkShare = 0.38f;
constexpr float kNarrowestWork = 300;
constexpr float kWidestWork = 560;

inline void Wrapped(const std::string& text, ImU32 tint, float size = metric::kText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

/// A box over the message with something to decide. Its height is that of what is inside.
struct Card {
    explicit Card(const char* id, float width, ImU32 edge = color::kLine) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(10), Px(metric::kMargin)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kLargeCorner));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
        ImGui::PushStyleColor(ImGuiCol_Border, edge);
        ImGui::BeginChild(id, {width, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
    }
    ~Card() { ImGui::EndChild(); }
    Card(const Card&) = delete;
    Card& operator=(const Card&) = delete;
};

inline std::string TimeText(double seconds) { return seconds >= 60 ? std::format("{:.0f}m {:.0f}s", std::floor(seconds / 60), std::fmod(seconds, 60)) : std::format("{:.0f}s", seconds); }

} // namespace next
