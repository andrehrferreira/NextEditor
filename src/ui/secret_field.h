#pragma once
#include <imgui.h>

namespace next {

/// ImGui keeps what a field had and the letters that came from the keyboard. This clears those of a passphrase or a key.
void WipeField(ImGuiID field);

} // namespace next
