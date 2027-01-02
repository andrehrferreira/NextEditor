#include "team_page/page_parts.h"
#include "ui/item_names.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include <algorithm>
#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

namespace next {
namespace {

constexpr float kField = 320, kLabel = 110;

/// The name of a field, and the place of what comes next: below it when the name is too long to stand before it.
void BeginField(const char* label) {
    ImGui::AlignTextToFramePadding();
    if (ImGui::CalcTextSize(label, nullptr, true).x < Px(kLabel) - ImGui::GetStyle().ItemSpacing.x) {
        Muted(label);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
        ImGui::TextWrapped("%s", label);
        ImGui::PopStyleColor();
        ImGui::Dummy({0, ImGui::GetFrameHeight()});
    }
    ImGui::SameLine(Px(kLabel));
    ImGui::SetNextItemWidth(std::min(Px(kField), ImGui::GetContentRegionAvail().x));
}

} // namespace

void AlignToButton() {
    const FieldRow field;
    ImGui::AlignTextToFramePadding();
}

void StayInRow(const char* image, const char* label) {
    const float end = ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + TextButtonWidth(image, label);
    if (end < ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) ImGui::SameLine();
}

void TextField(const char* label, const char* hint, std::string& text, const char* tooltip) {
    const FieldRow field;
    BeginField(label);
    ImGui::InputTextWithHint((std::string("##") + label).c_str(), hint, &text);
    NameItem(label);
    Tooltip(tooltip);
}

bool IsEmpty(const std::string& text) { return text.find_first_not_of(" \t") == std::string::npos; }

void ChoiceField(const char* label, int& current, const std::vector<const char*>& names) {
    const FieldRow field;
    BeginField(label);
    if (!BeginSelect((std::string("##") + label).c_str(), names[static_cast<size_t>(current)])) return NameItem(label);
    for (int i = 0; i < static_cast<int>(names.size()); ++i)
        if (MenuEntry(names[static_cast<size_t>(i)], nullptr, nullptr, i == current)) current = i;
    ImGui::EndCombo();
}

} // namespace next
