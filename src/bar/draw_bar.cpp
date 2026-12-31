#include "bar/bar_state.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

/// Text of the bar at 100 percent, in pixels. Nothing in it is smaller.
constexpr float kBarText = 16;
constexpr float kDot = 5, kRowHeight = 32;
constexpr size_t kLinesOfTalk = 6;
constexpr const char *kWorking = "working", *kWaits = "waits for the person";

BarLook g_look;

/// Of a part of a colour, by the rule of WCAG 2.
float Light(ImU32 color) {
    const auto part = [&](int shift) {
        const float value = static_cast<float>(color >> shift & 0xFF) / 255;
        return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * part(IM_COL32_R_SHIFT) + 0.7152f * part(IM_COL32_G_SHIFT) + 0.0722f * part(IM_COL32_B_SHIFT);
}

/// Each text of the bar goes through here, so that the checks know how well it can be read.
void Note(ImU32 text, ImU32 behind) {
    const float one = Light(text) + 0.05f, other = Light(behind) + 0.05f;
    g_look.lowestContrast = std::min(g_look.lowestContrast, std::max(one, other) / std::min(one, other));
    g_look.smallestText = std::min(g_look.smallestText, ImGui::GetFontSize() * Px(kBarText) / TextPx(kBarText));
}

void Write(const std::string& text, ImU32 color, ImU32 behind = color::kPanel) {
    Note(color, behind);
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void Dot(ImU32 tint) {
    const float line = ImGui::GetTextLineHeight(), radius = Px(kDot);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float text = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset; // beside a button the text is lower
    ImGui::GetWindowDrawList()->AddCircleFilled({from.x + radius, from.y + text + line / 2 + Px(1)}, radius, tint);
    ImGui::Dummy({radius * 2, line});
    ImGui::SameLine(0, Px(metric::kMargin));
}

struct Word {
    const char* text;
    ImU32 tint;
};

/// A dot and a word, because a colour alone says nothing to who does not see it.
Word WordOfMicrophone(const std::string& state) {
    if (state == "listening") return {"Waiting for its name", color::kGreen};
    if (state == "hearing") return {"Hearing you", color::kRed};
    if (state == "muted") return {"Microphone muted", color::kGold};
    return {"Microphone off", color::kMuted};
}

Word WordOfState(const std::string& state) {
    if (state == kWorking) return {"Working", color::kBlue};
    if (state == kWaits) return {"Waits for you", color::kGold};
    if (state == "interrupted") return {"Interrupted", color::kRed};
    if (state.starts_with("stopped at the limit")) return {"At the limit", color::kRed};
    if (state.empty()) return {"No conversation", color::kMuted};
    return {"Ready", color::kGreen};
}

void DrawHeader(const BarState& state, float width, const BarAct& act) {
    const float side = Px(metric::kField), y = ImGui::GetCursorPosY();
    const float buttons = width - ImGui::GetStyle().WindowPadding.x - 3 * side - 2 * ImGui::GetStyle().ItemSpacing.x;
    ImGui::AlignTextToFramePadding();
    PushText(GetFonts().bold, kBarText);
    Write(std::string(icon::kSparkles) + "  Assistant", color::kText);
    ImGui::PopFont();
    if (state.microphone != "none") {
        const Word word = WordOfMicrophone(state.microphone);
        ImGui::SameLine(0, Px(metric::kDialogMargin));
        Dot(word.tint);
        Write(word.text, color::kText);
    }
    const float zoom = GetSettings().Number("assistant.zoom");
    ImGui::SetCursorPos({buttons, y});
    if (IconButton("smaller", icon::kMinus, "Smaller (Ctrl -)", false, zoom > 1)) act({{"do", "zoom"}, {"by", -1}});
    ImGui::SameLine();
    if (IconButton("larger", icon::kPlus, "Larger (Ctrl +)", false, zoom < 3)) act({{"do", "zoom"}, {"by", 1}});
    ImGui::SameLine();
    if (IconButton("hide", icon::kX, "Hide (Esc)")) act({{"do", "hide"}});
    g_look.grip = ImGui::GetCursorPosY(), g_look.gripEnd = buttons;
    ImGui::Dummy({0, 0});
}

/// A text on one line, cut with an ellipsis where the next thing begins.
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

/// One conversation. A press brings its window to the front.
void DrawProject(const BarState::Project& each, const BarAct& act) {
    const ImVec2 from = ImGui::GetCursorScreenPos(), size{ImGui::GetContentRegionAvail().x, Px(kRowHeight)};
    const bool isPressed = ImGui::InvisibleButton("project", size);
    const bool isHovered = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList& list = *ImGui::GetWindowDrawList();
    const ImU32 behind = isHovered ? color::kHover : color::kPanel;
    list.AddRectFilled(from, {from.x + size.x, from.y + size.y}, behind, Px(metric::kSmallCorner));
    const Word word = WordOfState(each.state);
    const float margin = Px(metric::kMargin), y = from.y + (size.y - ImGui::GetTextLineHeight()) / 2;
    list.AddCircleFilled({from.x + margin + Px(kDot), from.y + size.y / 2 + Px(1)}, Px(kDot), word.tint);
    const float words = from.x + size.x - margin - ImGui::CalcTextSize(word.text).x;
    Note(word.tint, behind);
    list.AddText({words, y}, word.tint, word.text);
    float x = from.x + 2 * margin + 2 * Px(kDot);
    PushText(GetFonts().bold, kBarText);
    OneLine({x, y}, words - margin, each.project, color::kText, behind);
    x += ImGui::CalcTextSize(each.project.c_str()).x + margin;
    ImGui::PopFont();
    OneLine({x, y}, words - margin, each.title, color::kMuted, behind);
    if (isPressed) act({{"do", "open"}, {"process", each.process}, {"session", each.session}});
}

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

void DrawQuestion(const BarState::Question& question, const BarAct& act) {
    Block("question", question.isRisky ? color::kRed : color::kGold, [&] {
        PushText(GetFonts().bold, kBarText);
        Write(question.project + " asks", question.isRisky ? color::kRed : color::kGold, color::kSurface);
        ImGui::PopFont();
        Write(question.title, color::kText, color::kSurface);
        if (!question.detail.empty()) Write(question.detail, color::kMuted, color::kSurface);
        if (question.isRisky) Write("This can destroy something. Read it before you answer", color::kRed, color::kSurface);
        for (size_t i = 0; i < question.choices.size(); ++i) {
            const std::string& choice = question.choices[i];
            const float width = ImGui::CalcTextSize(choice.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x;
            if (i && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            if (TextButton("", choice.c_str())) act({{"do", "answer"}, {"id", question.id}, {"choice", choice}});
            ImGui::PopID();
        }
    });
}

void DrawOrder(const BarState::Order& order, const BarAct& act) {
    Block("order", color::kBlue, [&] {
        PushText(GetFonts().bold, kBarText);
        Write("For " + order.project, color::kBlue, color::kSurface);
        ImGui::PopFont();
        Write(order.text, color::kText, color::kSurface);
        if (!order.note.empty()) Write("The assistant adds: " + order.note, color::kMuted, color::kSurface);
        if (TextButton(icon::kSend, "Send", true)) act({{"do", "confirm"}, {"id", order.id}});
        ImGui::SameLine();
        if (TextButton("", "Do not send")) act({{"do", "cancel"}, {"id", order.id}});
    });
}

} // namespace

void SetBarColors() {
    SetThemeColors({{"muted", IM_COL32(190, 190, 190, 255)}, {"faint", IM_COL32(184, 184, 184, 255)}, {"red", IM_COL32(244, 172, 166, 255)}});
}

void SetBarSizes(float scale) {
    const float ofEditor = GetSettings().Number("appearance.scale") / 100;
    // Never smaller than the editor at 100 percent. ApplyTheme counts the scale of the editor itself.
    ApplyTheme(scale * std::max(ofEditor * GetSettings().Number("assistant.zoom"), 1.0f) / ofEditor);
    ImGui::GetStyle().FontScaleMain = 1;
}

BarLook DrawBar(const BarState& state, float width, float most, bool takesKeyboard, const BarAct& act) {
    g_look = {.smallestText = 1000, .lowestContrast = 21};
    static std::string written;
    ImGui::SetNextWindowPos({0, 0});
    // Not the size that ImGui finds, which stays inside of the window of now and so never lets it grow.
    static float whole = 0;
    ImGui::SetNextWindowSize({width, std::clamp(whole, 1.0f, most)});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color::kPanel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0); // Windows makes the corners round
    ImGui::Begin("Assistant", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | (whole > most ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse));
    PushText(nullptr, kBarText);
    DrawHeader(state, width, act);
    if (!state.problem.empty()) Write(state.problem, color::kRed);
    if (state.question) DrawQuestion(*state.question, act);
    if (state.order) DrawOrder(*state.order, act);
    if (state.projects.empty()) Write("No window is open", color::kMuted);
    for (size_t i = 0; i < state.projects.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        DrawProject(state.projects[i], act);
        ImGui::PopID();
    }
    if (!state.talk.empty()) ImGui::Separator();
    for (size_t i = state.talk.size() > kLinesOfTalk ? state.talk.size() - kLinesOfTalk : 0; i < state.talk.size(); ++i) {
        const bool isPerson = state.talk[i].who == "you";
        Write((isPerson ? "You: " : "") + state.talk[i].text, isPerson ? color::kMuted : color::kText);
    }
    if (state.canWrite) {
        ImGui::SetNextItemWidth(-1);
        if (takesKeyboard) ImGui::SetKeyboardFocusHere();
        Note(color::kFaint, color::kField);
        if (ImGui::InputTextWithHint("##say", "Write to the assistant", &written, ImGuiInputTextFlags_EnterReturnsTrue) && !written.empty()) {
            act({{"do", "say"}, {"text", written}});
            written.clear();
        }
    }
    ImGui::PopFont();
    whole = std::ceil(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + ImGui::GetStyle().WindowPadding.y);
    g_look.height = std::min(whole, most);
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    return g_look;
}

} // namespace next
