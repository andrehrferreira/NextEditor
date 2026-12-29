#pragma once
#include <imgui.h>

namespace next {

/// Draws a letter that the font of the terminal does not have, such as a check mark or one of Japanese, with a font of Windows.
/// `room` is how wide it may be, and `height` the one of the text around it. The fonts are opened when a letter needs them.
void DrawSign(char32_t letter, ImVec2 from, float room, float height, ImU32 tint);
/// For the checks: letters that no font of this computer had.
size_t MissingSigns();

} // namespace next
