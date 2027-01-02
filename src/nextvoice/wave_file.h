#pragma once
#include "nextvoice/sound.h"
#include <filesystem>
#include <optional>

namespace next::voice {

/// Files of sound are for checks only: a stand-in for the microphone, and a place for the speech that nobody should hear.
/// Only 16 bits, one channel, kRate. Nothing for any other.
std::optional<Sound> ReadWave(const std::filesystem::path& file);
/// Under another name until it is whole, so that who waits for the file never reads half of it.
bool WriteWave(const std::filesystem::path& file, const Sound& sound);

} // namespace next::voice
