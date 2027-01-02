#pragma once
#include "nextvoice/sound.h"
#include <chrono>
#include <filesystem>
#include <mutex>

namespace next::voice {

/// Stands for the microphone and the loudspeakers in a check, so that none of the computer is opened: a file is what the person
/// says, and silence comes after it. What the program says goes nowhere, or is heard by this microphone as in a room.
class StandIn : public Microphone, public Loudspeaker {
public:
    /// `echo` is how loud the microphone hears the loudspeakers, from 0 to 1. `isFast` does not wait for the clock, and ends some
    /// seconds after the file.
    StandIn(Sound said, float echo, bool isFast);

    MicrophoneIs Read(Sound& sound) override;
    void Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) override;

private:
    const Sound m_said;
    const float m_echo;
    const bool m_isFast;
    const std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
    size_t m_given = 0;
    std::mutex m_mutex;
    Sound m_plays;
    size_t m_played = 0;
};

/// Loudspeakers that write each thing said to <folder>/<number>.wav, from 1, and are done at once.
class FileLoudspeaker : public Loudspeaker {
public:
    explicit FileLoudspeaker(std::filesystem::path folder) : m_folder(std::move(folder)) {}
    void Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) override;

private:
    std::filesystem::path m_folder;
    int m_count = 0;
};

} // namespace next::voice
