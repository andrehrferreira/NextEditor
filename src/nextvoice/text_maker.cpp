#include "nextvoice/text_maker.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <thread>

namespace next::voice {

namespace {

constexpr float kLoud = 0.7f, kMostGain = 30; // the model does not hear quiet speech well
constexpr unsigned kThreads = 4;

/// How the library works. Without the second line its threads wait for work by turning in circles, which took twice the processor.
std::string Quiet(const Files& files) {
    std::ofstream(files.folder / "quiet.config", std::ios::binary) << "SessionConfig.session.disable_prepacking=1\nSessionConfig.session.intra_op.allow_spinning=0\n";
    std::error_code error;
    return files.At(std::filesystem::is_regular_file(files.folder / "quiet.config", error) ? "quiet.config" : "text/ort.config");
}

} // namespace

TextMaker::Recognizer TextMaker::Load() const {
    const std::string encoder = m_files.At("text/encoder.int8.onnx"), decoder = m_files.At("text/decoder.int8.onnx"), joiner = m_files.At("text/joiner.int8.onnx"),
                      tokens = m_files.At("text/tokens.txt"), provider = "cpu:" + Quiet(m_files);
    SherpaOnnxOfflineRecognizerConfig config{};
    config.feat_config = {.sample_rate = kRate, .feature_dim = 80};
    config.model_config.transducer = {.encoder = encoder.c_str(), .decoder = decoder.c_str(), .joiner = joiner.c_str()};
    config.model_config.tokens = tokens.c_str();
    config.model_config.num_threads = static_cast<int32_t>(std::clamp(std::thread::hardware_concurrency() / 2, 1u, kThreads));
    config.model_config.provider = provider.c_str();
    config.model_config.model_type = "nemo_transducer";
    config.decoding_method = "greedy_search";
    return m_library.createRecognizer(&config);
}

void TextMaker::Warm() {
    m_used = std::chrono::steady_clock::now();
    if (!m_recognizer.valid()) m_recognizer = std::async(std::launch::async, [this] { return Load(); }).share();
}

std::optional<Text> TextMaker::Read(std::span<const float> sound) {
    Warm();
    const Recognizer recognizer = m_recognizer.get();
    m_isBroken = !recognizer;
    if (m_isBroken) return std::nullopt;
    float loudest = 0;
    for (const float sample : sound) loudest = std::max(loudest, std::abs(sample));
    const float gain = loudest > 0 ? std::min(kLoud / loudest, kMostGain) : 1;
    Sound louder(sound.begin(), sound.end());
    for (float& sample : louder) sample *= gain;

    const SherpaOnnxOfflineStream* sentence = m_library.createSentence(recognizer);
    m_library.feedSentence(sentence, kRate, louder.data(), static_cast<int32_t>(louder.size()));
    m_library.decodeSentence(recognizer, sentence);
    Text text;
    if (const SherpaOnnxOfflineRecognizerResult* result = m_library.sentenceText(sentence)) {
        text.text = result->text ? result->text : "";
        float sum = 0;
        if (result->ys_log_probs)
            for (int i = 0; i < result->count; ++i) sum += result->ys_log_probs[i];
        if (result->ys_log_probs && result->count) text.confidence = std::clamp(std::exp(sum / static_cast<float>(result->count)), 0.0f, 1.0f);
        m_library.destroyText(result);
    }
    m_library.destroySentence(sentence);
    std::ranges::fill(louder, 0.0f);
    m_used = std::chrono::steady_clock::now();
    return text;
}

void TextMaker::RestWhenIdle() {
    if (m_recognizer.valid() && std::chrono::steady_clock::now() - m_used > m_rest) Unload();
}

void TextMaker::Unload() {
    if (!m_recognizer.valid()) return;
    if (const Recognizer recognizer = m_recognizer.get()) m_library.destroyRecognizer(recognizer);
    m_recognizer = {};
}

} // namespace next::voice
