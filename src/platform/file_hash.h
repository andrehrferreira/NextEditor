#pragma once
#include <filesystem>
#include <string>

namespace next {

/// SHA-256 of what is in a file, in small letters. Empty when it cannot be read. A large one takes seconds.
std::string HashOfFile(const std::filesystem::path& file);

} // namespace next
