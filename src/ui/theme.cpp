#include "ui/theme.h"
#include "settings/settings.h"
#include "ui/emoji_font.h"
#include <filesystem>
#include <initializer_list>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

Fonts g_fonts;
/// Moves the icons down to the middle of the line.
constexpr float kIconDrop = 2.5f;
/// ImGui sizes a text by the height of its line, which is 1.33 times the letter in Segoe UI and 1 time in others. The
/// faces are loaded so that this line holds a text of metric::kText in all of them.
constexpr float kLineOfLetter = metric::kLine / metric::kText;
float g_scale = 1;
int g_version = -1;
ImFont* g_faces[2] = {};

/// Loads a font of the OS and merges the icons into it. Returns nullptr when the file does not exist. `height` is what
/// the face takes above and below the line of the letters, for a letter of 1.
ImFont* LoadFace(const char* file, float height, std::initializer_list<const char*> iconFonts) {
#ifdef _WIN32
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const std::filesystem::path path = std::filesystem::path(windows) / "Fonts" / file;
#else
    const std::filesystem::path path(file);
#endif
    if (!std::filesystem::exists(path)) return nullptr;
    ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    ImFontConfig letters;
    letters.ExtraSizeScale = height / kLineOfLetter;
    static constexpr ImWchar kJoiner[] = {0x200D, 0x200D, 0}; // the faces draw a bar for it, and between two emoji nothing must show
    letters.GlyphExcludeRanges = kJoiner;
    ImFont* font = atlas->AddFontFromFileTTF(reinterpret_cast<const char*>(path.u8string().c_str()), metric::kLine, &letters);
    for (const char* iconFont : iconFonts) {
        if (!font || !std::filesystem::exists(iconFont)) continue;
        ImFontConfig icons;
        icons.MergeMode = true;
        icons.ExtraSizeScale = metric::kIcon / metric::kLine;
        icons.GlyphOffset = {0, kIconDrop};
        icons.GlyphMinAdvanceX = metric::kIcon;
        atlas->AddFontFromFileTTF(iconFont, metric::kLine, &icons);
    }
    if (font) MergeEmoji(font);
    return font;
}

void SetColors(ImVec4* colors) {
    const auto set = [&](ImGuiCol slot, ImU32 value) { colors[slot] = ImGui::ColorConvertU32ToFloat4(value); };
    set(ImGuiCol_Text, color::kText);
    set(ImGuiCol_TextDisabled, color::kFaint);
    set(ImGuiCol_WindowBg, color::kPanel);
    set(ImGuiCol_ChildBg, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_PopupBg, IM_COL32(32, 33, 34, 255));
    set(ImGuiCol_Border, color::kLine);
    set(ImGuiCol_FrameBg, color::kField);
    set(ImGuiCol_FrameBgHovered, IM_COL32(28, 28, 28, 255));
    set(ImGuiCol_FrameBgActive, IM_COL32(18, 18, 18, 255));
    for (const ImGuiCol slot : {ImGuiCol_TitleBg, ImGuiCol_TitleBgActive, ImGuiCol_TitleBgCollapsed}) set(slot, color::kPanel);
    set(ImGuiCol_MenuBarBg, color::kTitle);
    set(ImGuiCol_ScrollbarBg, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_ScrollbarGrab, IM_COL32(74, 74, 74, 255));
    set(ImGuiCol_ScrollbarGrabHovered, IM_COL32(98, 98, 98, 255));
    set(ImGuiCol_ScrollbarGrabActive, IM_COL32(118, 118, 118, 255));
    set(ImGuiCol_CheckMark, color::kAccent);
    set(ImGuiCol_CheckboxSelectedBg, IM_COL32(74, 74, 74, 255));
    set(ImGuiCol_SliderGrab, IM_COL32(200, 200, 200, 255));
    set(ImGuiCol_SliderGrabActive, color::kAccent);
    set(ImGuiCol_Button, color::kSurface);
    set(ImGuiCol_ButtonHovered, color::kSelection);
    set(ImGuiCol_ButtonActive, IM_COL32(70, 70, 70, 255));
    set(ImGuiCol_Header, color::kSelection);
    set(ImGuiCol_HeaderHovered, color::kHover);
    set(ImGuiCol_HeaderActive, color::kSelection);
    set(ImGuiCol_Separator, color::kLine);
    set(ImGuiCol_SeparatorHovered, IM_COL32(110, 110, 110, 255));
    set(ImGuiCol_SeparatorActive, color::kAccent);
    set(ImGuiCol_ResizeGrip, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_ResizeGripHovered, color::kSelection);
    set(ImGuiCol_ResizeGripActive, color::kFaint);
    set(ImGuiCol_Tab, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_TabDimmed, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_TabHovered, color::kHover);
    set(ImGuiCol_TabSelected, color::kPanel);
    set(ImGuiCol_TabDimmedSelected, color::kPanel);
    set(ImGuiCol_TabSelectedOverline, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_TabDimmedSelectedOverline, IM_COL32_BLACK_TRANS);
    set(ImGuiCol_DockingPreview, IM_COL32(238, 238, 238, 70));
    set(ImGuiCol_ModalWindowDimBg, IM_COL32(0, 0, 0, 130));
    set(ImGuiCol_DockingEmptyBg, color::kBackground);
    set(ImGuiCol_PlotHistogram, IM_COL32(190, 190, 190, 255));
    set(ImGuiCol_TableHeaderBg, color::kSurface);
    set(ImGuiCol_TableRowBgAlt, IM_COL32(255, 255, 255, 5));
    set(ImGuiCol_TextSelectedBg, IM_COL32(137, 185, 239, 90));
    set(ImGuiCol_DragDropTarget, color::kAccent);
    set(ImGuiCol_NavCursor, color::kBlue);
    set(ImGuiCol_UnsavedMarker, color::kText);
}

} // namespace

const Fonts& GetFonts() { return g_fonts; }

void LoadFonts(const char* iconFont, const char* logoFont) {
#ifdef _WIN32
    constexpr float kSegoe = 1.33f, kOne = 1; // ascent and descent in the file of each face
    ImFont* fallback = LoadFace("segoeui.ttf", kSegoe, {iconFont, logoFont});
    const auto load = [&](const char* file, float height) {
        ImFont* font = LoadFace(file, height, {iconFont, logoFont});
        return font ? font : fallback;
    };
    g_faces[0] = fallback;
    g_faces[1] = load("bahnschrift.ttf", kOne);
    g_fonts.bold = load("seguisb.ttf", kSegoe);
    g_fonts.mono = load("consola.ttf", kOne);
#else
    constexpr float kOne = 1.15f;
    ImFont* fallback = LoadFace("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", kOne, {iconFont, logoFont});
    if (!fallback) fallback = ImGui::GetIO().Fonts->AddFontDefault();
    const auto load = [&](const char* file, float height) {
        ImFont* font = LoadFace(file, height, {iconFont, logoFont});
        return font ? font : fallback;
    };
    g_faces[0] = fallback;
    g_faces[1] = fallback;
    g_fonts.bold = load("/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf", kOne);
    g_fonts.mono = load("/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf", kOne);
#endif
}

void ApplyTheme(float scale) {
    const Settings& settings = GetSettings();
    g_scale = scale;
    g_version = settings.Version();
    scale *= settings.Number("appearance.scale") / 100;
    ImGui::GetIO().FontDefault = g_fonts.body = g_faces[settings.Choice("appearance.font")];
    ImGuiStyle style;
    SetColors(style.Colors);
    style.FontSizeBase = metric::kLine;
    style.WindowPadding = {metric::kMargin, metric::kMargin};
    const bool isCompact = settings.Text("appearance.rows") == "Compact";
    style.FramePadding = {6, ((isCompact ? metric::kRow : metric::kField) - metric::kLine) / 2};
    style.ItemSpacing = {metric::kGap, isCompact ? metric::kGap : metric::kCorner};
    style.ItemInnerSpacing = {6, 4};
    style.CellPadding = {metric::kMargin, 2};
    style.IndentSpacing = metric::kIndent;
    style.ScrollbarSize = metric::kScrollbar;
    style.GrabMinSize = 10;
    style.WindowRounding = metric::kLargeCorner;
    style.ChildRounding = 0;
    style.FrameRounding = metric::kSmallCorner;
    style.PopupRounding = metric::kLargeCorner;
    style.ScrollbarRounding = metric::kScrollbar / 2;
    style.GrabRounding = metric::kSmallCorner;
    style.TabRounding = metric::kCorner;
    style.WindowBorderSize = 1;
    style.FrameBorderSize = 0;
    style.PopupBorderSize = 1;
    style.TabBarBorderSize = 0;
    style.TabBarOverlineSize = 0;
    style.DockingSeparatorSize = metric::kGap;
    style.WindowMenuButtonPosition = ImGuiDir_None;
    style.SeparatorTextBorderSize = 1;
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style.FontScaleMain = settings.Number("appearance.text-size") / metric::kText;
    style.HoverDelayShort = settings.Number("appearance.tooltip-delay") / 1000;
    ImGui::GetStyle() = style;
}

void RefreshTheme() {
    if (g_version != GetSettings().Version()) ApplyTheme(g_scale);
}

const std::vector<ThemeColor>& ThemeColors() {
    static const std::vector<ThemeColor> colors = {
        {"title", &color::kTitle},     {"background", &color::kBackground}, {"panel", &color::kPanel}, {"strip", &color::kStrip}, {"edge", &color::kEdge},
        {"surface", &color::kSurface}, {"field", &color::kField},           {"line", &color::kLine},   {"selection", &color::kSelection}, {"hover", &color::kHover},
        {"text", &color::kText},       {"muted", &color::kMuted},           {"faint", &color::kFaint}, {"accent", &color::kAccent}, {"cyan", &color::kCyan},
        {"blue", &color::kBlue},       {"gold", &color::kGold},             {"red", &color::kRed},     {"green", &color::kGreen}};
    return colors;
}

void SetThemeColors(const std::map<std::string, ImU32>& changed) {
    static const std::vector<ImU32> own = [] {
        std::vector<ImU32> values;
        for (const ThemeColor& each : ThemeColors()) values.push_back(*each.value);
        return values;
    }();
    for (size_t i = 0; i < own.size(); ++i) {
        const auto found = changed.find(ThemeColors()[i].name);
        *ThemeColors()[i].value = found == changed.end() ? own[i] : found->second;
    }
    g_version = -1; // the next frame gives them to ImGui too
}

float Px(float length) { return length * ImGui::GetStyle().FontScaleDpi; }
float TextPx(float size) { return Px(size) * ImGui::GetStyle().FontScaleMain * kLineOfLetter; }
void PushText(ImFont* face, float size) { ImGui::PushFont(face, size * kLineOfLetter); }

} // namespace next
