#include "bar/bar_parts.h"
#include "ui/icons.h"
#include <algorithm>
#include <format>

namespace next {

MicrophoneWord WordOfMicrophone(const BarState& state) {
    const std::string& now = state.microphone;
    if (now == "listening") return {"Listening", color::kGreen, true};
    if (now == "hearing") return {"Hearing you", color::kRed, true};
    if (now == "muted") return {"Muted", color::kGold, true};
    if (now == "starting") return {"Starting", color::kMuted, true};
    if (now == "no-microphone") return {"No microphone", color::kRed, true};
    if (now == "stopped") return {"Voice stopped", color::kRed};
    if (now == "missing") return {"Voice files missing", color::kGold};
    if (now == "downloading") return {state.voiceFiles ? std::format("Downloading {}%", state.voiceFiles->percent) : "Downloading", color::kBlue};
    if (now == "unpacking") return {"Unpacking", color::kBlue};
    return {"Microphone off", color::kMuted};
}

void DrawMicrophone(const BarState& state, float end, const BarAct& act) {
    const MicrophoneWord word = WordOfMicrophone(state);
    const bool isStopped = state.microphone == "stopped", isMuted = state.microphone == "muted";
    const float margin = Px(metric::kMargin) * 0.75f, dot = 2 * Px(kDot), height = ImGui::GetFrameHeight();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float wanted = 3 * margin + dot + ImGui::CalcTextSize(word.text.c_str()).x;
    const ImVec2 size{std::min(wanted, end - ImGui::GetCursorPosX()), height};
    if (size.x <= 0) return;
    ImU32 behind = color::kPanel;
    if (word.canMute || isStopped) {
        const float left = ImGui::GetCursorPosX();
        const bool isPressed = ImGui::InvisibleButton("microphone", size);
        FrameLook().holeFrom = left, FrameLook().holeEnd = left + size.x;
        if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) behind = color::kHover;
        Tooltip(isStopped ? "The voice fell four times. Press to start it again" : isMuted ? "Press to hear again" : "Press to mute. Then nothing is heard");
        if (isPressed) act({{"do", isStopped ? "show" : "mute"}});
    } else ImGui::Dummy(size);
    ImDrawList& list = *ImGui::GetWindowDrawList();
    list.AddRectFilled(from, {from.x + size.x, from.y + size.y}, behind, Px(metric::kSmallCorner));
    list.AddCircleFilled({from.x + margin + dot / 2, from.y + size.y / 2 + Px(1)}, dot / 2, word.tint);
    OneLine({from.x + 2 * margin + dot, from.y + (size.y - ImGui::GetTextLineHeight()) / 2}, from.x + size.x, word.text, color::kText, behind);
}

void DrawVoiceFiles(const BarState::VoiceFiles& files, const std::string& microphone, const BarAct& act) {
    const bool isComing = microphone == "downloading" || microphone == "unpacking";
    const ImU32 edge = isComing ? color::kBlue : color::kGold;
    Block("voice files", edge, [&] {
        PushText(GetFonts().bold, kBarText);
        Write(isComing ? "The files of the voice are coming" : "The voice needs its files", edge, color::kSurface);
        ImGui::PopFont();
        if (!files.hasProgram) return Write("This copy of the editor has no program for the voice, so there is nothing to download", color::kMuted, color::kSurface);
        if (isComing || files.done) Write(std::format("{} of {} MB from {}", files.done, files.size, files.from), color::kText, color::kSurface);
        else Write(std::format("{} MB from {}", files.size, files.from), color::kText, color::kSurface);
        for (const BarState::VoiceFiles::Piece& piece : files.pieces) Write(std::format("{}. Licence {}", piece.name, piece.licence), color::kMuted, color::kSurface);
        if (!files.problem.empty()) Write(files.problem, color::kRed, color::kSurface);
        if (isComing ? TextButton(icon::kSquare, "Stop") : TextButton(icon::kDownload, files.done ? "Go on" : "Download", true)) act({{"do", isComing ? "stop_voice_files" : "get_voice_files"}});
    });
}

} // namespace next
