#pragma once
#include <atomic>
#include <cstddef>
#include <vector>

namespace next::voice {

/// All sound in this program is one channel with this many samples in a second, each from -1 to 1. It lives in memory only.
constexpr int kRate = 16000;
using Sound = std::vector<float>;

constexpr size_t Samples(double seconds) {
    return static_cast<size_t>(seconds * kRate);
}

enum class MicrophoneIs { There, Missing, Ended };

class Microphone {
public:
    virtual ~Microphone() = default;
    /// Waits about a tenth of a second and gives all that came. Only a stand-in ends.
    virtual MicrophoneIs Read(Sound& sound) = 0;
};

class Loudspeaker {
public:
    virtual ~Loudspeaker() = default;
    /// Returns when all was heard or `stop` is true. `played` is what the person heard until now.
    virtual void Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) = 0;
};

} // namespace next::voice
