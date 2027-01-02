#pragma once
#include "code/syntax.h"
#include "settings/settings.h"
#include "ui/widgets.h"
#include <cmath>
#include <imgui_internal.h>
#include <string_view>

namespace next {

constexpr float kGutterEnd = 4;

inline size_t Index(int value) { return static_cast<size_t>(value); }

/// The face of the code in its own size, whatever the size of the rest.
inline void PushFace() { PushText(GetFonts().mono, GetSettings().Number("code.text-size") / ImGui::GetStyle().FontScaleMain); }

inline bool IsContinuation(char letter) { return (static_cast<unsigned char>(letter) & 0xC0) == 0x80; }

/// The columns of the letter that begins at `at`: two for an emoji, none for what only joins or changes others. Only while the
/// face of the code is the one in use.
inline int ColumnsOf(std::string_view text, size_t at) {
    constexpr unsigned char kThreeBytes = 0xE0; // no letter with fewer is wide
    if (static_cast<unsigned char>(text[at]) < kThreeBytes) return 1;
    unsigned int letter = 0;
    ImTextCharFromUtf8(&letter, text.data() + at, text.data() + text.size());
    ImFontBaked* face = ImGui::GetFontBaked();
    return static_cast<int>(std::lround(face->GetCharAdvance(static_cast<ImWchar>(letter)) / face->GetCharAdvance('0')));
}

/// Moves `at` over a number of columns, and not past the end nor into the parts of one letter. Returns how many there were.
inline int Skip(std::string_view text, size_t& at, size_t end, int columns) {
    int skipped = 0;
    while (at < end) {
        const int next = ColumnsOf(text, at);
        if (skipped >= columns && next > 0) break;
        skipped += next;
        do ++at;
        while (at < end && IsContinuation(text[at]));
    }
    return skipped;
}

} // namespace next
