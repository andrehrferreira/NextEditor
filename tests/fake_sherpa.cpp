// The library of the voice without its models, for tests/test_nextvoice.py: each word is a tone. Its pitch says which line of text/tokens.txt it is,
// and a short silence parts it from the next. What is loud is speech.
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#define SHERPA_ONNX_BUILD_SHARED_LIBS
#define SHERPA_ONNX_BUILD_MAIN_LIB
#include "sherpa-onnx/c-api.h"

namespace {

constexpr int kRate = 16000, kLowest = 200, kStep = 50; // Hz, as in test_nextvoice.py
constexpr int kGap = kRate / 50, kShortest = kRate / 10;
constexpr float kLoud = 0.02f;

/// Notes beside the words when the model comes and goes.
void Note(const std::filesystem::path& file, const char* what) {
    std::ofstream(file, std::ios::app | std::ios::binary) << what << "\n";
}

} // namespace

struct SherpaOnnxVoiceActivityDetector {
    int quiet = kRate;
};

struct SherpaOnnxOfflineRecognizer {
    std::vector<std::string> words;
    std::filesystem::path notes;
};

struct SherpaOnnxOfflineStream {
    std::vector<float> sound;
    std::string text;
    std::vector<float> sure;
};

const SherpaOnnxVoiceActivityDetector* SherpaOnnxCreateVoiceActivityDetector(const SherpaOnnxVadModelConfig* config, float) {
    return std::filesystem::file_size(config->silero_vad.model) ? new SherpaOnnxVoiceActivityDetector : nullptr;
}

void SherpaOnnxVoiceActivityDetectorAcceptWaveform(const SherpaOnnxVoiceActivityDetector* detector, const float* samples, int32_t n) {
    int& quiet = const_cast<SherpaOnnxVoiceActivityDetector*>(detector)->quiet;
    for (int32_t i = 0; i < n; ++i) quiet = std::abs(samples[i]) > kLoud ? 0 : quiet + 1;
}

int32_t SherpaOnnxVoiceActivityDetectorDetected(const SherpaOnnxVoiceActivityDetector* detector) {
    return detector->quiet < kShortest;
}

void SherpaOnnxVoiceActivityDetectorClear(const SherpaOnnxVoiceActivityDetector*) {}

void SherpaOnnxVoiceActivityDetectorReset(const SherpaOnnxVoiceActivityDetector* detector) {
    const_cast<SherpaOnnxVoiceActivityDetector*>(detector)->quiet = kRate;
}

const SherpaOnnxOfflineRecognizer* SherpaOnnxCreateOfflineRecognizer(const SherpaOnnxOfflineRecognizerConfig* config) {
    const std::filesystem::path words(std::u8string_view(reinterpret_cast<const char8_t*>(config->model_config.tokens)));
    auto* recognizer = new SherpaOnnxOfflineRecognizer{.words = {}, .notes = words.parent_path() / "notes.txt"};
    std::ifstream file(words, std::ios::binary);
    for (std::string word; std::getline(file, word);) recognizer->words.push_back(word);
    Note(recognizer->notes, "in");
    if (!recognizer->words.empty()) return recognizer;
    delete recognizer;
    return nullptr;
}

void SherpaOnnxDestroyOfflineRecognizer(const SherpaOnnxOfflineRecognizer* recognizer) {
    Note(recognizer->notes, "out");
    delete recognizer;
}

const SherpaOnnxOfflineStream* SherpaOnnxCreateOfflineStream(const SherpaOnnxOfflineRecognizer*) {
    return new SherpaOnnxOfflineStream;
}

void SherpaOnnxAcceptWaveformOffline(const SherpaOnnxOfflineStream* stream, int32_t, const float* samples, int32_t n) {
    const_cast<SherpaOnnxOfflineStream*>(stream)->sound.assign(samples, samples + n);
}

void SherpaOnnxDecodeOfflineStream(const SherpaOnnxOfflineRecognizer* recognizer, const SherpaOnnxOfflineStream* given) {
    auto& stream = *const_cast<SherpaOnnxOfflineStream*>(given);
    stream.sound.resize(stream.sound.size() + kGap + 1); // the last word ends too
    int begin = -1, last = -1, crossings = 0;
    bool isAbove = false;
    for (int i = 0; i < static_cast<int>(stream.sound.size()); ++i) {
        const float sample = stream.sound[static_cast<size_t>(i)];
        if (std::abs(sample) > kLoud) {
            if (begin < 0) begin = i, crossings = 0, isAbove = sample > 0;
            if (isAbove != (sample > 0)) ++crossings;
            isAbove = sample > 0;
            last = i;
        } else if (begin >= 0 && i - last > kGap) {
            const double pitch = crossings * 0.5 * kRate / std::max(1, last - begin);
            const auto word = static_cast<size_t>(std::max(0.0, std::round((pitch - kLowest) / kStep)));
            if (last - begin > kGap && word < recognizer->words.size()) {
                stream.text += (stream.text.empty() ? "" : " ") + recognizer->words[word];
                stream.sure.push_back(std::log(0.9f));
            }
            begin = -1;
        }
    }
}

void SherpaOnnxDestroyOfflineStream(const SherpaOnnxOfflineStream* stream) {
    delete stream;
}

const SherpaOnnxOfflineRecognizerResult* SherpaOnnxGetOfflineStreamResult(const SherpaOnnxOfflineStream* stream) {
    auto* result = new SherpaOnnxOfflineRecognizerResult{};
    result->text = stream->text.c_str();
    result->ys_log_probs = const_cast<float*>(stream->sure.data());
    result->count = static_cast<int32_t>(stream->sure.size());
    return result;
}

void SherpaOnnxDestroyOfflineRecognizerResult(const SherpaOnnxOfflineRecognizerResult* result) {
    delete result;
}
