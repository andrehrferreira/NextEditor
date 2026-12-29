#pragma once
#include "platform/json_text.h"
#include <vector>

/// One picture of a file: its size, how many it has, its pixels and what is wrong with it.
next::Json ReadOne(const std::vector<unsigned char>& file, int moment);
/// What the clipboard gives back. It is another thing on each system: picture_copy_probe.cpp and picture_copy_probe_linux.cpp.
next::Json Copy(const std::vector<unsigned char>& file);
next::Json Hung(const std::vector<unsigned char>& file, int milliseconds);
