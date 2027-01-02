#include "nextvoice/speech_runs.h"
#include <algorithm>

namespace next::voice {

namespace {

constexpr int kWindow = 512;               // what the model looks at
constexpr float kShortest = 0.1f;          // seconds that the detector waits before it says that the silence began
constexpr size_t kPause = Samples(0.3);

} // namespace

SpeechRuns::SpeechRuns(const Library& library, const Files& files) : m_library(library) {
    const std::string model = files.At("silence/silero_vad.onnx");
    SherpaOnnxVadModelConfig config{};
    config.silero_vad = {.model = model.c_str(), .threshold = 0.5f, .min_silence_duration = kShortest, .min_speech_duration = 0.05f, .window_size = kWindow, .max_speech_duration = 60};
    config.sample_rate = kRate;
    config.num_threads = 1;
    config.provider = "cpu";
    m_detector = library.createDetector(&config, 35);
}

void SpeechRuns::StartAt(uint64_t sample) {
    m_library.resetDetector(m_detector);
    m_library.clearDetector(m_detector);
    m_last = {};
    m_rest.clear();
    m_at = sample;
}

void SpeechRuns::Feed(std::span<const float> sound) {
    m_rest.insert(m_rest.end(), sound.begin(), sound.end());
    size_t done = 0;
    for (; done + kWindow <= m_rest.size(); done += kWindow, m_at += kWindow) {
        m_library.feedDetector(m_detector, m_rest.data() + done, kWindow);
        m_library.clearDetector(m_detector); // it keeps a copy of each run, and nobody takes it
        if (!m_library.isSpeech(m_detector)) continue;
        if (!m_last.end || m_at > m_last.end + kPause) m_last.begin = m_at;
        m_last.end = std::max(m_last.begin + 1, m_at + kWindow - Samples(kShortest));
    }
    m_rest.erase(m_rest.begin(), m_rest.begin() + static_cast<ptrdiff_t>(done));
}

} // namespace next::voice
