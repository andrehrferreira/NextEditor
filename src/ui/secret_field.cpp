#include "ui/secret_field.h"
#include "platform/crash_report.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <cstring>
#endif

#include <imgui_internal.h>

// Only the types, to clear the letters that a field keeps for its undo.
namespace ImStb {
#include "imstb_textedit.h"
}

namespace next {
namespace {

#ifndef _WIN32
inline void SecureZeroMemory(void* ptr, size_t size) {
    if (ptr && size) ::explicit_bzero(ptr, size);
}
#endif

void WipeVector(ImVector<char>& text) {
    if (text.Data) SecureZeroMemory(text.Data, static_cast<size_t>(text.Capacity));
}

} // namespace

void WipeField(ImGuiID field) {
    ImGuiContext& g = *GImGui;
    if (g.ActiveId == field) ImGui::ClearActiveID();
    if (ImGuiInputTextState& state = g.InputTextState; state.ID == field) {
        WipeVector(state.TextA), WipeVector(state.TextToRevertTo), WipeVector(state.CallbackTextBackup);
        state.TextLen = 0;
        ClearInCrash(1, nullptr, 0);
        if (state.Stb) SecureZeroMemory(state.Stb->undostate.undo_char, sizeof state.Stb->undostate.undo_char);
    }
    if (g.InputTextDeactivatedState.ID == field) WipeVector(g.InputTextDeactivatedState.TextA);
    WipeVector(g.ClipboardHandlerData); // one that was pasted
    ImVector<ImWchar>& letters = g.IO.InputQueueCharacters;
    if (letters.Data) SecureZeroMemory(letters.Data, static_cast<size_t>(letters.Capacity) * sizeof(ImWchar));
    // Those of the frames that went by. The ones that wait for the next frame stay.
    for (int i = g.InputEventsQueue.Size; i < g.InputEventsQueue.Capacity; ++i)
        if (g.InputEventsQueue.Data[i].Type == ImGuiInputEventType_Text) g.InputEventsQueue.Data[i].Text.Char = 0;
    for (ImGuiInputEvent& event : g.InputEventsTrail)
        if (event.Type == ImGuiInputEventType_Text) event.Text.Char = 0;
}

} // namespace next
