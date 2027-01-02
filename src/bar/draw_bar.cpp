#include "bar/bar_parts.h"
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
#include <utility>

namespace next {
namespace {

constexpr float kRowHeight = 32;
constexpr size_t kLinesOfTalk = 6;
constexpr const char *kWorking = "working", *kWaits = "waits for the person";

/// The end of the order is on the screen, with its buttons. A long one has no room to be there whole.
bool g_seesSend = false;

/// A dot and a word, because a colour alone says nothing to who does not see it.
struct Word {
    const char* text;
    ImU32 tint;
};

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
        ImGui::SameLine(0, Px(metric::kDialogMargin));
        DrawMicrophone(state, buttons - ImGui::GetStyle().ItemSpacing.x, act);
    }
    const float zoom = GetSettings().Number("assistant.zoom");
    ImGui::SetCursorPos({buttons, y});
    if (IconButton("smaller", icon::kMinus, "Smaller (Ctrl -)", false, zoom > 1)) act({{"do", "zoom"}, {"by", -1}});
    ImGui::SameLine();
    if (IconButton("larger", icon::kPlus, "Larger (Ctrl +)", false, zoom < 3)) act({{"do", "zoom"}, {"by", 1}});
    ImGui::SameLine();
    if (IconButton("hide", icon::kX, "Hide (Esc)")) act({{"do", "hide"}});
    FrameLook().grip = ImGui::GetCursorPosY(), FrameLook().gripEnd = buttons;
    ImGui::Dummy({0, 0});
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

void DrawQuestion(const BarState::Question& question, const BarAct& act) {
    Block("question", question.isRisky ? color::kRed : color::kGold, [&] {
        PushText(GetFonts().bold, kBarText);
        Write(question.project + " asks", question.isRisky ? color::kRed : color::kGold, color::kSurface);
        ImGui::PopFont();
        Write(question.title, color::kText, color::kSurface);
        if (!question.detail.empty()) Write(question.detail, color::kMuted, color::kSurface);
        if (question.isRisky) Write("This can destroy something. Read it before you answer", color::kRed, color::kSurface);
        if (question.choices.empty()) Write("Only its window has the answers", color::kMuted, color::kSurface);
        bool isFirst = true;
        const auto button = [&](const std::string& text) {
            const float width = ImGui::CalcTextSize(text.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x;
            if (!std::exchange(isFirst, false) && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x) ImGui::SameLine();
            return TextButton("", text.c_str());
        };
        for (size_t i = 0; i < question.choices.size(); ++i) {
            const std::string number = std::to_string(i + 1);
            std::string text = number + "  " + question.choices[i];
            if (ImGui::CalcTextSize(text.c_str()).x + 2 * ImGui::GetStyle().FramePadding.x > ImGui::GetContentRegionAvail().x) { // a button cuts what does not fit in it
                Write(text, color::kText, color::kSurface);
                text = number, isFirst = true;
            }
            ImGui::PushID(static_cast<int>(i));
            if (button(text)) act({{"do", "answer"}, {"id", question.id}, {"choice", i}});
            ImGui::PopID();
        }
        if (button("Open the window")) act({{"do", "open"}, {"process", question.process}, {"session", question.session}});
        if (question.others && button(std::format("Later ({} more)", question.others))) act({{"do", "later"}, {"id", question.id}});
    });
}

std::string WhenItGoes(const BarState::Order& order) {
    if (order.needsConfirm) return std::format("Waits for you: Enter, Send, or write \"confirm {}\"", order.project);
    if (!order.goesIn) return "Goes by itself when the answer is done and you see all of this. Esc stops it";
    return std::format("Goes in {} second{}. Esc stops it", order.goesIn, order.goesIn == 1 ? "" : "s");
}

void DrawOrder(const BarState::Order& order, const BarAct& act) {
    Block("order", order.needsConfirm ? color::kGold : color::kBlue, [&] {
        PushText(GetFonts().bold, kBarText);
        Write("For " + order.project, order.needsConfirm ? color::kGold : color::kBlue, color::kSurface);
        ImGui::PopFont();
        Write(order.text, color::kText, color::kSurface);
        if (!order.note.empty()) Write("The assistant adds: " + order.note, color::kMuted, color::kSurface);
        Write(WhenItGoes(order), order.needsConfirm ? color::kGold : color::kBlue, color::kSurface);
        if (TextButton(icon::kSend, "Send", true)) act({{"do", "confirm"}, {"id", order.id}});
        ImGui::SameLine();
        if (TextButton("", "Do not send")) act({{"do", "cancel"}, {"id", order.id}});
    });
    const ImRect& seen = ImGui::GetCurrentWindow()->InnerRect;
    FrameLook().isOrderWhole = ImGui::GetItemRectMin().y >= seen.Min.y && ImGui::GetItemRectMax().y <= seen.Max.y;
    g_seesSend = ImGui::GetItemRectMin().y < seen.Max.y && ImGui::GetItemRectMax().y <= seen.Max.y && ImGui::GetItemRectMax().y > seen.Min.y;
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
    FrameLook() = {.smallestText = 1000, .lowestContrast = 21};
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
    if (state.voiceFiles) DrawVoiceFiles(*state.voiceFiles, state.microphone, act); // under what a press answers, which it would move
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
        if (ImGui::InputTextWithHint("##say", "Write to the assistant", &written, ImGuiInputTextFlags_EnterReturnsTrue)) {
            if (!written.empty()) act({{"do", "say"}, {"text", written}});
            else if (state.order && g_seesSend && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) act({{"do", "confirm"}, {"id", state.order->id}});
            written.clear(); // and a key that is held sends no order
            ImGui::SetKeyboardFocusHere(-1); // Enter leaves the field, and the next one is for the order that comes
        }
    }
    ImGui::PopFont();
    whole = std::ceil(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + ImGui::GetStyle().WindowPadding.y);
    FrameLook().height = std::min(whole, most);
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    return FrameLook();
}

} // namespace next
