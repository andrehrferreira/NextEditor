#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace next {

/// SHA-256 of a file in small letters, empty when it cannot be read. For another thread than the one of the window.
std::string HashOfFile(const std::filesystem::path& file);
std::string HashOfText(std::string_view text);

} // namespace next
