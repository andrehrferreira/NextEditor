#pragma once
#include <filesystem>
#include <sherpa-onnx/c-api.h>
#include <string>

namespace next::voice {

/// The functions of sherpa-onnx that this program uses. The library is not in the editor: it comes with the models when the person
/// turns the voice on, and is loaded while the program runs.
struct Library {
    decltype(&SherpaOnnxCreateVoiceActivityDetector) createDetector;
    decltype(&SherpaOnnxVoiceActivityDetectorAcceptWaveform) feedDetector;
    decltype(&SherpaOnnxVoiceActivityDetectorDetected) isSpeech;
    decltype(&SherpaOnnxVoiceActivityDetectorClear) clearDetector;
    decltype(&SherpaOnnxVoiceActivityDetectorReset) resetDetector;
    decltype(&SherpaOnnxCreateOfflineRecognizer) createRecognizer;
    decltype(&SherpaOnnxDestroyOfflineRecognizer) destroyRecognizer;
    decltype(&SherpaOnnxCreateOfflineStream) createSentence;
    decltype(&SherpaOnnxAcceptWaveformOffline) feedSentence;
    decltype(&SherpaOnnxDecodeOfflineStream) decodeSentence;
    decltype(&SherpaOnnxDestroyOfflineStream) destroySentence;
    decltype(&SherpaOnnxGetOfflineStreamResult) sentenceText;
    decltype(&SherpaOnnxDestroyOfflineRecognizerResult) destroyText;
};

/// The files below the folder that the host downloaded.
struct Files {
    std::filesystem::path folder;
    std::string At(const char* name) const;
    /// The name of the first that is not there, empty when all are. The library ends the program when it misses one.
    std::string Missing() const;
};

/// The library from files/library/, empty problem when it is ready.
std::string LoadLibraryOfVoice(const Files& files, Library& library);

} // namespace next::voice
