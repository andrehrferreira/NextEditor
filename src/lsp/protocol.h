#pragma once
#include "platform/json_text.h"
#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace next {

/// Takes the messages of a language server out of what it writes: a header with "Content-Length: 12", an empty line, and 12 bytes.
class FrameReader {
public:
    /// Calls `take` for each message that is whole now. False when what comes is no protocol, and then nothing more can be read.
    bool Read(std::string_view text, const std::function<void(std::string_view message)>& take);

private:
    std::string m_text;
    /// Of the message that comes, when its header was read.
    std::size_t m_size = 0;
    bool m_hasSize = false;
};

/// A message with its header. What is no UTF-8 in it is replaced.
std::string Framed(const Json& message);

/// A place in a line, from bytes to the units of UTF-16 that the protocol counts, and back. A place after the end is the end, and one
/// inside of a letter is its start.
int UnitsFromBytes(std::string_view line, int bytes);
int BytesFromUnits(std::string_view line, int units);

/// file:///F:/a%20b.cpp
std::string AddressOf(const std::filesystem::path& file);
/// The file of an address as it is written there, with /. Empty when it is no file.
std::string PathOfAddress(std::string_view address);
/// The file of an address, the same text for all the ways to write it: small letters, with /. Empty when it is no file.
std::string FileKeyOfAddress(std::string_view address);
std::string FileKeyOf(const std::filesystem::path& file);

} // namespace next
