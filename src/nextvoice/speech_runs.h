#pragma once
#include "nextvoice/library.h"
#include "nextvoice/sound.h"
#include <cstdint>
#include <span>

namespace next::voice {

/// Where somebody spoke, in samples since the program began. A short pause between two words is in no run of its own.
struct Run {
    uint64_t begin = 0, end = 0;
};

/// Tells voice from silence and from noise, all the time.
class SpeechRuns {
public:
    SpeechRuns(const Library& library, const Files& files);
    bool Works() const { return m_detector != nullptr; }

    /// Forgets all. The sound that comes next begins at this sample.
    void StartAt(uint64_t sample);
    void Feed(std::span<const float> sound);
    /// The last one, which may still go on. Its end is 0 when nobody spoke.
    Run Last() const { return m_last; }

private:
    const Library& m_library;
    const SherpaOnnxVoiceActivityDetector* m_detector = nullptr;
    Run m_last;
    Sound m_rest; // less than one window of the model
    uint64_t m_at = 0;
};

} // namespace next::voice
