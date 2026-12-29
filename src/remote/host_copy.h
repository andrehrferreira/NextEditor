#pragma once
#include <filesystem>

namespace next {

/// Puts the host that comes with this editor in host/<build>/ of the folder of what the editor remembers, when it is not there yet, so
/// that the host and the keepers never hold the folder of the editor. Gives that program, and an empty path when it could not. Two
/// windows can do it at the same time.
std::filesystem::path CopyOfHost(const std::filesystem::path& store);

} // namespace next
