#include "ui/widgets.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include <algorithm>
#include <cctype>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

/// Part of a row that the name of a value takes.
constexpr float kLabelShare = 0.42f;

constexpr float kTooltipWidth = 480;
constexpr int kTooltipLines = 12;

} // namespace

bool Matches(std::string_view text, std::string_view query) {
    const auto equal = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
    return query.empty() || !std::ranges::search(text, query, equal).empty();
}

void Tooltip(const char* text) {
    NameItem(text);
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) return;
    // The first message of a conversation can be pages long: it wraps, and only its first lines are shown.
    ImGui::SetNextWindowSizeConstraints({0, 0}, {FLT_MAX, kTooltipLines * ImGui::GetTextLineHeight() + 2 * ImGui::GetStyle().WindowPadding.y});
    if (ImGui::BeginTooltipEx(ImGuiTooltipFlags_OverridePrevious, ImGuiWindowFlags_NoScrollbar)) {
        ImGui::PushTextWrapPos(Px(kTooltipWidth));
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

FieldRow::FieldRow() { ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(8), (Px(metric::kField) - ImGui::GetFontSize()) * 0.5f)); }
FieldRow::~FieldRow() { ImGui::PopStyleVar(); }

bool IconButton(const char* id, const char* icon, const char* tooltip, bool active, bool enabled) {
    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, active ? color::kSelection : IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? color::kAccent : color::kMuted);
    const float side = Px(metric::kAction);
    ImGuiWindowTempData& place = ImGui::GetCurrentWindow()->DC;
    if (place.IsSameLine && place.CursorPos.y == place.CursorPosPrevLine.y) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, ImFloor((place.CurrLineSize.y - side) * 0.5f)));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, Px(metric::kCorner));
    // ImGui would make the line higher to put the icon on the base of the text, and the next button would be lower than this one.
    const float base = std::exchange(place.CurrLineTextBaseOffset, 0.0f);
    const bool pressed = ImGui::Button(icon, {side, side});
    place.PrevLineTextBaseOffset = std::max(place.PrevLineTextBaseOffset, base);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::EndDisabled();
    Tooltip(tooltip);
    ImGui::PopID();
    return pressed;
}

bool CopyButton(const char* id, const char* tooltip) {
    constexpr double kShown = 1.5; // seconds
    static ImGuiID last = 0;
    static double until = 0;
    const ImGuiID own = ImGui::GetID(id);
    const bool isDone = own == last && ImGui::GetTime() < until;
    if (!IconButton(id, isDone ? icon::kCheck : icon::kCopy, isDone ? "Copied" : tooltip, isDone)) return false;
    last = own, until = ImGui::GetTime() + kShown;
    return true;
}

bool IsOver(ImVec2 from, ImVec2 to) { return ImGui::IsMouseHoveringRect(from, to) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem); }

bool Checkbox(const char* label, bool* value) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    ImGui::PushStyleColor(ImGuiCol_Border, IM_COL32(74, 75, 77, 255));
    // ImGui makes the box as high as the text with its padding, and it has to be 18 in the middle of a row.
    const float row = ImGui::GetFrameHeight(), padding = (Px(metric::kCheckbox) - ImGui::GetFontSize()) * 0.5f, top = ImGui::GetCursorPosY();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding, padding));
    ImGui::SetCursorPosY(top + (row - Px(metric::kCheckbox)) * 0.5f);
    const bool changed = ImGui::Checkbox(label, value);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    return changed;
}

bool TextButton(const char* icon, const char* text, bool primary, float width) {
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, color::kAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32_WHITE);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, IM_COL32(205, 205, 205, 255));
        ImGui::PushStyleColor(ImGuiCol_Text, color::kBackground);
    }
    const std::string label = *icon ? Labeled(icon, text) : text;
    const FieldRow field;
    const bool pressed = ImGui::Button(label.c_str(), {width, 0});
    if (primary) ImGui::PopStyleColor(4);
    return pressed;
}

bool SearchField(const char* id, const char* hint, std::string& text, float width) {
    ImGui::PushID(id);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::SetNextItemWidth(width);
    const FieldRow field;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(6 + metric::kTwistie), style.FramePadding.y));
    const bool changed = ImGui::InputTextWithHint("##search", hint, &text, ImGuiInputTextFlags_EscapeClearsAll);
    ImGui::PopStyleVar();
    ImGui::GetWindowDrawList()->AddText({origin.x + Px(6), origin.y + style.FramePadding.y}, color::kFaint, icon::kSearch);
    ImGui::PopID();
    return changed;
}

namespace {

/// The arrow of a section, in the 16 pixels from `x`.
void DrawTwistie(float x, float top, float height, bool isOpen, ImU32 tint) {
    ImGui::GetWindowDrawList()->AddText({x, top + (height - ImGui::GetFontSize()) * 0.5f}, tint, isOpen ? icon::kChevronDown : icon::kChevronRight);
}

} // namespace

bool Section(const char* title) {
    ImGui::GetStateStorage()->SetBool(ImGui::GetCurrentWindow()->ID, true); // for the names of the values under it
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float height = Px(metric::kRow);
    const bool isFirst = ImGui::GetCursorPosY() <= ImGui::GetCursorStartPos().y;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(2), (height - ImGui::GetFontSize()) * 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Header, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32_BLACK_TRANS);
    const bool open = ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (!isFirst) draw->AddRectFilled(from, {from.x + ImGui::GetItemRectMax().x - ImGui::GetItemRectMin().x - Px(metric::kMargin), from.y + 1}, color::kLine);
    DrawTwistie(from.x, from.y, height, open, color::kText);
    PushText(GetFonts().bold, metric::kSmallText);
    draw->AddText({from.x + Px(metric::kSectionText), from.y + (height - ImGui::GetFontSize()) * 0.5f}, color::kText, title, ImGui::FindRenderedTextEnd(title));
    ImGui::PopFont();
    return open;
}

namespace {

/// From the edge of a menu to its text. The highlight of a row goes kGap from the edge.
constexpr float kMenuPadding = metric::kWideMargin;

struct MenuPadding {
    MenuPadding() {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(kMenuPadding), Px(metric::kCorner)));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(metric::kMargin), ImGui::GetStyle().ItemSpacing.y)); // between an icon and its text
    }
    ~MenuPadding() { ImGui::PopStyleVar(2); }
};

} // namespace

bool BeginMenuPopup(const char* id) {
    const MenuPadding padding;
    return ImGui::BeginPopup(id);
}

bool BeginContextMenu(const char* id) {
    const MenuPadding padding;
    return ImGui::BeginPopupContextItem(id);
}

bool BeginMenuOf(const char* name, bool enabled) {
    const MenuPadding padding;
    return ImGui::BeginMenu(name, enabled);
}

bool MenuEntry(const char* label, const char* icon, const char* keys, bool selected, bool enabled) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * Px(kMenuPadding - metric::kGap), Px(metric::kMenuRow) - ImGui::GetFontSize()));
    const bool pressed = ImGui::MenuItemEx(label, icon, keys, selected, enabled);
    ImGui::PopStyleVar();
    return pressed;
}

bool MenuEntryWithDetail(const char* label, const char* detail, const char* icon, const char* keys) {
    const float column = Px(metric::kTwistie + metric::kGap), above = (Px(metric::kMenuRow) - ImGui::GetFontSize()) / 2;
    const float titleEnd = ImGui::CalcTextSize(label).x, keysWidth = ImGui::CalcTextSize(keys).x;
    PushText(nullptr, metric::kTinyText);
    const ImVec2 below = ImGui::CalcTextSize(detail);
    ImGui::PopFont();
    const float height = Px(metric::kMenuRow) + (*detail ? below.y + above : 0);
    const float needs = column + std::max(titleEnd + (*keys ? Px(metric::kWideMargin) + keysWidth : 0), below.x);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2 * Px(kMenuPadding - metric::kGap), 0));
    ImGui::Dummy({needs, height}); // the menu gets as wide as its widest entry
    ImGui::SetCursorScreenPos(from);
    const bool pressed = ImGui::Selectable((std::string("##") + label).c_str(), false, 0, {0, height});
    ImGui::PopStyleVar();
    NameItem(label);
    const float right = ImGui::GetItemRectMax().x - Px(kMenuPadding - metric::kGap);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText({from.x, from.y + above}, color::kText, icon);
    draw->AddText({from.x + column, from.y + above}, color::kText, label);
    draw->AddText({right - keysWidth, from.y + above}, color::kMuted, keys);
    PushText(nullptr, metric::kTinyText);
    draw->AddText({from.x + column, from.y + Px(metric::kMenuRow) - above / 2}, color::kFaint, detail);
    ImGui::PopFont();
    return pressed;
}

void Tinted(const char* text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
}

void Muted(const char* text) { Tinted(text, color::kMuted); }

void SectionNote(const char* text) {
    ImGui::Indent(Px(metric::kSectionText));
    ImGui::PushTextWrapPos(0);
    Muted(text);
    ImGui::PopTextWrapPos();
    ImGui::Unindent(Px(metric::kSectionText));
}

void FieldLabel(const char* name) {
    NameRow(name);
    const float left = ImGui::GetCursorPosX(), column = ImFloor(ImGui::GetContentRegionAvail().x * kLabelShare);
    const float indent = ImGui::GetStateStorage()->GetBool(ImGui::GetCurrentWindow()->ID) ? Px(metric::kSectionText) : 0;
    ImGui::SetCursorPosX(left + indent);
    ImGui::AlignTextToFramePadding();
    ClippedText(name, column - indent - Px(metric::kGap), color::kMuted);
    ImGui::SameLine(left + column);
    ImGui::SetNextItemWidth(-1);
}

void ReadOnlyField(const char* name, const char* value) {
    FieldLabel(name);
    ImGui::AlignTextToFramePadding();
    ClippedText(value, ImGui::GetContentRegionAvail().x, color::kText);
}

bool BeginSelect(const char* id, const char* shown) {
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float width = ImGui::CalcItemWidth(), arrow = Px(metric::kTwistie);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, Px(metric::kGap)));
    const bool isOpen = ImGui::BeginCombo(id, "", ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleVar();
    // The list is a window of its own, and the field is in the one below it.
    ImGuiWindow* window = isOpen ? ImGui::GetCurrentWindow()->ParentWindow : ImGui::GetCurrentWindow();
    if (window->SkipItems) return isOpen;
    const float height = ImGui::GetFrameHeight(), y = from.y + (height - ImGui::GetFontSize()) * 0.5f;
    const float left = from.x + ImGui::GetStyle().FramePadding.x, right = from.x + width - arrow;
    ImGui::RenderTextEllipsis(window->DrawList, {left, y}, {right, y + ImGui::GetFontSize()}, right, shown, nullptr, nullptr);
    window->DrawList->AddText({right + Px(3), y}, ImGui::GetColorU32(color::kMuted), icon::kChevronDown);
    return isOpen;
}

void Plate(ImVec2 from, ImVec2 size) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + size.x, from.y + size.y}, IM_COL32(28, 28, 28, 235), Px(4));
    draw->AddRect(from, {from.x + size.x, from.y + size.y}, color::kLine, Px(4));
}

int TabRow(const char* id, int current, std::initializer_list<const char*> names) {
    ImGui::PushID(id);
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    int index = 0;
    for (const char* name : names) {
        if (index) ImGui::SameLine(0, Px(4));
        ImGui::PushStyleColor(ImGuiCol_Text, index == current ? color::kText : color::kMuted);
        if (ImGui::Button(name)) current = index;
        ImGui::PopStyleColor();
        const ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
        if (index == current) ImGui::GetWindowDrawList()->AddRectFilled({from.x + Px(6), to.y - Px(2)}, {to.x - Px(6), to.y}, color::kAccent);
        ++index;
    }
    ImGui::PopStyleColor();
    ImGui::PopID();
    return current;
}

std::string Labeled(const char* icon, std::string_view text) { return std::string(icon) + "  " + std::string(text); }

std::string Quoted(std::string_view text) {
    std::string result = "\"";
    for (const char letter : text) {
        if (letter == '"' || letter == '\\') result += '\\';
        if (letter == '\n') result += "\\n";
        else if (static_cast<unsigned char>(letter) >= ' ') result += letter;
    }
    return result + "\"";
}

void EmptyState(const char* icon, const char* title, const char* detail) {
    const ImVec2 area = ImGui::GetContentRegionAvail();
    const float top = ImGui::GetCursorPosY() + std::max(0.0f, (area.y - Px(80)) * 0.4f);
    const auto line = [&](const char* text, float y, ImU32 tint) {
        const float width = std::min(ImGui::CalcTextSize(text).x, area.x);
        ImGui::SetCursorPos({ImGui::GetStyle().WindowPadding.x + (area.x - width) * 0.5f, top + y});
        ClippedText(text, area.x, tint);
    };
    line(icon, 0, color::kFaint);
    line(title, Px(24), color::kText);
    line(detail, Px(44), color::kMuted);
}

void ClippedText(const char* text, float width, ImU32 tint) {
    const float baseline = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset; // set by AlignTextToFramePadding
    ImVec2 from = ImGui::GetCursorScreenPos();
    from.y += baseline;
    const ImVec2 size = ImGui::CalcTextSize(text);
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), from, {from.x + width, from.y + size.y}, from.x + width, text, nullptr, &size);
    ImGui::PopStyleColor();
    ImGui::Dummy({std::min(width, size.x), size.y + baseline});
    if (size.x > width) Tooltip(text);
}

void AlignRight(float width) {
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - width));
}

} // namespace next
