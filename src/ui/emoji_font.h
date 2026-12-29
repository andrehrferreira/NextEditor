#pragma once
#include <imgui.h>

namespace next {

/// Gives a face the emoji of the system, in their colours, for the letters that nothing before them in the face has. The file
/// of the system is opened when the first one is drawn, so a window without emoji pays nothing. Without that file they stay "?".
void MergeEmoji(ImFont* face);
/// Whether the face has the letter itself, and not only by its emoji.
bool HasLetter(ImFont* face, ImWchar letter);
/// How many emoji were drawn into the texture of the letters, for the tests.
struct EmojiCount {
    int drawn = 0;
    int coloured = 0;
    bool isOpen = false;
};
const EmojiCount& CountEmoji();

} // namespace next
