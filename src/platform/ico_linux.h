#pragma once
#include "platform/ico.h"
#include <string_view>

namespace next {

/// The largest image in the bytes of an .ico file.
Pixels ReadIcoBytes(std::string_view content);

} // namespace next
