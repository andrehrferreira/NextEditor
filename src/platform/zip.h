#pragma once
#include <map>
#include <string>
#include <string_view>

namespace next {

/// Files of a .zip, by their path inside it. Unpacks in memory and writes nothing to disk.
/// Empty, with the reason in `problem`, when the file is damaged or has more bytes or files than these.
std::map<std::string, std::string> ReadZip(std::string_view bytes, std::string& problem, size_t mostBytes = 32u << 20, size_t mostFiles = 4096);

} // namespace next
