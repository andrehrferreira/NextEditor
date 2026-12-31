#pragma once
#include <string>

namespace next {

/// If this is the name of a file that holds keys or passwords: the same rule as KEY_FILES of python/nextbrowser.py.
bool IsKeyFile(const std::string& path);

} // namespace next
