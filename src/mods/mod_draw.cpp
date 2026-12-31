#include "app/app.h"
#include "mods/mod_module.h"
#include "mods/mod_version.h"
#include "mods/mods.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/widgets.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <imgui_stdlib.h>

/// What the module editor.ui asks for. A mod gives every length at 100 percent scale, and every place from the corner of the
/// window of the editor.
namespace next {
namespace {

bool g_hasNewColors = false;

ModContext& Drawing() {
    ModContext& now = RunningMod();
    if (now.place == ModPlace::Nowhere) throw std::runtime_error("ui draws only inside of a panel and in the event \"frame\"");
    return now;
}

/// For what stands in a panel, one under the other.
ModContext& InPanel() {
    ModContext& now = Drawing();
    if (now.place != ModPlace::Panel) throw std::runtime_error("This is only for a panel. In the event \"frame\" there are line, rect, circle, text_at and image_at");
    return now;
}

ImDrawList* Canvas() { return Drawing().place == ModPlace::Panel ? ImGui::GetWindowDrawList() : ImGui::GetForegroundDrawList(ImGui::GetMainViewport()); }

/// Far more than any window, and few enough for the arithmetic of a card.
float Length(const ModArguments& given, size_t index) { return Px(std::clamp(given.Number(index), -100000.0f, 100000.0f)); }

ImVec2 ToScreen(const ModArguments& given, size_t index) {
    const ImVec2 corner = ImGui::GetMainViewport()->Pos;
    return {corner.x + Length(given, index), corner.y + Length(given, index + 1)};
}

PyRef FromScreen(ImVec2 place) {
    const ImVec2 corner = ImGui::GetMainViewport()->Pos;
    return FromAll(FromNumber((place.x - corner.x) / Px(1)), FromNumber((place.y - corner.y) / Px(1)));
}

/// While it lives, the controls that come next are other ones than those with the same label before.
class Labelled {
public:
    explicit Labelled(const std::string& label) {
        ImGui::PushID(label.c_str());
        ImGui::PushID(RunningMod().version.labels[label]++);
    }
    ~Labelled() {
        ImGui::PopID();
        ImGui::PopID();
    }
    Labelled(const Labelled&) = delete;
    Labelled& operator=(const Labelled&) = delete;
};

ImU32 TextColorOf(const ModArguments& given, size_t index) { return IsNone(given[index]) ? color::kText : ToColor(given[index]); }

// ─── In a panel ─────────────────────────────────────────────────────────────

PyRef Text(const ModArguments& given) {
    InPanel();
    ImGui::PushStyleColor(ImGuiCol_Text, TextColorOf(given, 1));
    ImGui::TextWrapped("%s", given.Text(0).c_str());
    ImGui::PopStyleColor();
    return None();
}

PyRef Value(const ModArguments& given) {
    InPanel();
    ReadOnlyField(given.Text(0).c_str(), given.Text(1).c_str());
    return None();
}

PyRef Button(const ModArguments& given) {
    InPanel();
    const std::string label = given.Text(0);
    const float width = Length(given, 1);
    const Labelled id(label);
    const FieldRow row;
    return FromBool(ImGui::Button(label.empty() ? "##button" : label.c_str(), {width < 0 ? -1 : width, 0}));
}

PyRef Switch(const ModArguments& given) {
    InPanel();
    const std::string label = given.Text(0);
    bool isOn = given.Bool(1);
    const Labelled id(label);
    Checkbox(label.c_str(), &isOn);
    return FromBool(isOn);
}

PyRef Slider(const ModArguments& given) {
    InPanel();
    const std::string label = given.Text(0);
    const bool isWhole = IsInteger(given[1]) && IsInteger(given[2]) && IsInteger(given[3]);
    const Labelled id(label);
    FieldLabel(label.c_str());
    if (!isWhole) {
        constexpr float kFar = 1e30f; // what ImGui takes
        float value = given.Number(1);
        ImGui::SliderFloat("##value", &value, std::clamp(given.Number(2), -kFar, kFar), std::clamp(given.Number(3), -kFar, kFar), "%.2f");
        return FromNumber(value);
    }
    const auto whole = [&](size_t index) { return static_cast<int>(std::clamp(ToNumber(given[index]), -1e9, 1e9)); };
    int value = whole(1);
    ImGui::SliderInt("##value", &value, whole(2), whole(3));
    return FromInteger(value);
}

PyRef Input(const ModArguments& given) {
    InPanel();
    const std::string label = given.Text(0), hint = given.Text(2);
    std::string text = given.Text(1);
    const Labelled id(label);
    if (!label.empty()) FieldLabel(label.c_str());
    else ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##value", hint.c_str(), &text);
    return FromText(text);
}

PyRef Combo(const ModArguments& given) {
    InPanel();
    const std::string label = given.Text(0), chosen = given.Text(1);
    PyRef result = PyRef::Share(given[1]);
    const Labelled id(label);
    FieldLabel(label.c_str());
    if (!BeginSelect("##value", chosen.c_str())) return result;
    try {
        for (const PyRef& option : ToItems(given[2])) {
            const std::string text = ToText(option.Get());
            if (ImGui::Selectable(text.empty() ? "##empty" : text.c_str(), text == chosen)) result = option;
        }
    } catch (...) {
        ImGui::EndCombo();
        throw;
    }
    ImGui::EndCombo();
    return result;
}

PyRef SameLine(const ModArguments&) { return InPanel(), ImGui::SameLine(), None(); }
PyRef Separator(const ModArguments&) { return InPanel(), ImGui::Separator(), None(); }

PyRef Space(const ModArguments& given) {
    InPanel();
    const float width = Length(given, 0), height = Length(given, 1);
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width > 0 ? width : ImGui::GetContentRegionAvail().x, std::max(height, 0.0f)});
    return FromScreen(corner);
}

PyRef BeginChild(const ModArguments& given) {
    InPanel();
    const std::string name = given.Text(0);
    const Labelled id(name);
    ImGui::BeginChild(("##" + name).c_str(), {std::max(Length(given, 1), 0.0f), std::max(Length(given, 2), 0.0f)});
    return None();
}
PyRef EndChild(const ModArguments&) { return InPanel(), ImGui::EndChild(), None(); }

PyRef ShowTooltip(const ModArguments& given) { return InPanel(), Tooltip(given.Text(0).c_str()), None(); }
PyRef IsHovered(const ModArguments&) { return InPanel(), FromBool(ImGui::IsItemHovered()); }
PyRef IsClicked(const ModArguments&) { return InPanel(), FromBool(ImGui::IsItemClicked()); }

/// The picture of a file. A path that is not whole starts at the folder of the mod.
const Picture& PictureOf(const std::string& name) {
    const ModContext& now = RunningMod();
    const std::filesystem::path file = (now.app.Resolve(now.mod.code).parent_path() / PathFrom(name)).lexically_normal();
    now.version.pictures.insert(file);
    const Picture* picture = now.app.host.Load(file);
    if (!picture) throw std::runtime_error("There is no picture at " + PathText(file));
    return *picture;
}

/// A size of 0 comes from the other one, or from the picture.
ImVec2 SizeOf(const Picture& picture, ImVec2 wanted) {
    const float width = static_cast<float>(picture.width), height = static_cast<float>(picture.height);
    if (wanted.x <= 0 && wanted.y <= 0) return {Px(width), Px(height)};
    if (wanted.x <= 0) return {wanted.y * width / height, wanted.y};
    return {wanted.x, wanted.y <= 0 ? wanted.x * height / width : wanted.y};
}

PyRef Image(const ModArguments& given) {
    InPanel();
    const Picture& picture = PictureOf(given.Text(0));
    ImGui::Image(reinterpret_cast<ImTextureID>(picture.view), SizeOf(picture, {Length(given, 1), Length(given, 2)}));
    return None();
}

// ─── Over the window ────────────────────────────────────────────────────────

PyRef Line(const ModArguments& given) {
    Canvas()->AddLine(ToScreen(given, 0), ToScreen(given, 2), ToColor(given[4]), std::max(Length(given, 5), 0.0f));
    return None();
}

/// The width of a line, or 0 for a shape that is filled.
PyRef Rect(const ModArguments& given) {
    const ImVec2 from = ToScreen(given, 0), to(from.x + Length(given, 2), from.y + Length(given, 3));
    const ImU32 tint = ToColor(given[4]);
    const float line = Length(given, 5), corner = std::max(Length(given, 6), 0.0f);
    if (line > 0) Canvas()->AddRect(from, to, tint, corner, line);
    else Canvas()->AddRectFilled(from, to, tint, corner);
    return None();
}

PyRef Circle(const ModArguments& given) {
    const float radius = std::max(Length(given, 2), 0.0f), line = Length(given, 4);
    const ImU32 tint = ToColor(given[3]);
    if (line > 0) Canvas()->AddCircle(ToScreen(given, 0), radius, tint, 0, line);
    else Canvas()->AddCircleFilled(ToScreen(given, 0), radius, tint);
    return None();
}

float TextSizeOf(const ModArguments& given, size_t index) { return std::clamp(given.Number(index), 4.0f, 200.0f); }

PyRef TextAt(const ModArguments& given) {
    const std::string text = given.Text(2);
    Canvas()->AddText(nullptr, TextPx(TextSizeOf(given, 4)), ToScreen(given, 0), TextColorOf(given, 3), text.c_str());
    return None();
}

PyRef MeasureText(const ModArguments& given) {
    Drawing();
    PushText(nullptr, TextSizeOf(given, 1));
    const ImVec2 size = ImGui::CalcTextSize(given.Text(0).c_str());
    ImGui::PopFont();
    return FromAll(FromNumber(size.x / Px(1)), FromNumber(size.y / Px(1)));
}

PyRef ImageAt(const ModArguments& given) {
    const Picture& picture = PictureOf(given.Text(2));
    const ImVec2 from = ToScreen(given, 0), size = SizeOf(picture, {Length(given, 3), Length(given, 4)});
    Canvas()->AddImage(reinterpret_cast<ImTextureID>(picture.view), from, {from.x + size.x, from.y + size.y});
    return None();
}

/// Corner and size of what is free in the panel, or of the whole window.
PyRef Area(const ModArguments&) {
    const bool isPanel = Drawing().place == ModPlace::Panel;
    const ImVec2 size = isPanel ? ImGui::GetContentRegionAvail() : ImGui::GetMainViewport()->Size;
    std::vector<PyRef> parts = ToItems(FromScreen(isPanel ? ImGui::GetCursorScreenPos() : ImGui::GetMainViewport()->Pos).Get());
    return FromAll(parts[0], parts[1], FromNumber(size.x / Px(1)), FromNumber(size.y / Px(1)));
}

PyRef Mouse(const ModArguments&) {
    Drawing();
    if (!ImGui::IsMousePosValid()) return FromAll(FromNumber(-1), FromNumber(-1));
    return FromScreen(ImGui::GetMousePos());
}

} // namespace

ImU32 ToColor(PyObject* object) {
    const auto refuse = [](const std::string& text) -> std::runtime_error { return std::runtime_error(text + " is not a color. Write \"#89b9ef\", \"#89b9ef80\", (137, 185, 239) or a color of the theme, such as \"blue\""); };
    std::array<int, 4> parts = {0, 0, 0, 255};
    if (!IsText(object)) {
        const std::vector<PyRef> items = ToItems(object);
        if (items.size() < 3 || items.size() > 4) throw refuse("This list");
        for (size_t i = 0; i < items.size(); ++i) parts[i] = static_cast<int>(std::clamp(ToNumber(items[i].Get()), 0.0, 255.0));
        return IM_COL32(parts[0], parts[1], parts[2], parts[3]);
    }
    const std::string text = ToText(object);
    for (const ThemeColor& each : ThemeColors())
        if (text == each.name) return *each.value;
    if (!text.starts_with('#') || (text.size() != 7 && text.size() != 9)) throw refuse(text);
    for (size_t i = 0; i * 2 + 1 < text.size(); ++i) {
        const char *from = text.data() + 1 + i * 2, *to = from + 2;
        if (std::from_chars(from, to, parts[i], 16).ptr != to) throw refuse(text);
    }
    return IM_COL32(parts[0], parts[1], parts[2], parts[3]);
}

void NoteColorChange() { g_hasNewColors = true; }
bool TakeColorChange() { return std::exchange(g_hasNewColors, false); }

std::vector<ModFunction> ModDrawFunctions() {
    return {
        {"ui_text", Text},           {"ui_value", Value},         {"ui_button", Button},     {"ui_checkbox", Switch},      {"ui_slider", Slider},
        {"ui_input", Input},         {"ui_combo", Combo},         {"ui_same_line", SameLine}, {"ui_separator", Separator}, {"ui_space", Space},
        {"ui_begin_child", BeginChild}, {"ui_end_child", EndChild}, {"ui_tooltip", ShowTooltip}, {"ui_hovered", IsHovered}, {"ui_clicked", IsClicked},
        {"ui_image", Image},         {"ui_line", Line},           {"ui_rect", Rect},         {"ui_circle", Circle},        {"ui_text_at", TextAt},
        {"ui_text_size", MeasureText}, {"ui_image_at", ImageAt}, {"ui_area", Area},      {"ui_mouse", Mouse},
    };
}

} // namespace next
