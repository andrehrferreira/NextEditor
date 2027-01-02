#pragma once
#include <string_view>

namespace next {

/// Names of projects as the voice brings them: in other pieces, such as "assets três d" for "Assets3D", or only alike, such as "Set 3D".
/// What is only alike says which project can be meant. Nearly the name is less than that, and may stand for it where only one is possible.

/// If this is the name and nothing else, with the same letters and numbers, however they are cut into words.
bool IsNameOf(std::string_view said, std::string_view project);
/// How far this is from the name by its sound, from 0, or -1 when it is too far to be meant.
int SoundDistance(std::string_view said, std::string_view project);
/// If at most a third of its sound is another one. "sim" is alike for a project "Site", and may not confirm its order.
bool IsNearlyNameOf(std::string_view said, std::string_view project);

} // namespace next
