#pragma once

#include "agent/timeline.h"
#include <string>
#include <string_view>

namespace next {

std::string BuildHandoff(const Timeline& timeline, std::string_view fromName, size_t upTo = std::string::npos);

} // namespace next
