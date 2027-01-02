#include "nextvoice/library.h"
#include <windows.h>

namespace next::voice {

namespace {

constexpr const char* kFiles[] = {
    "library/onnxruntime.dll", "library/sherpa-onnx-c-api.dll", "silence/silero_vad.onnx",
    "text/encoder.int8.onnx", "text/encoder.int8.weights", "text/decoder.int8.onnx", "text/joiner.int8.onnx", "text/tokens.txt", "text/ort.config",
};

/// Only from this folder and from Windows itself, never from the folder that is open or from PATH.
HMODULE Load(const std::filesystem::path& file) {
    return LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

template <typename Function>
bool Take(HMODULE module, const char* name, Function& function) {
    function = reinterpret_cast<Function>(reinterpret_cast<void (*)()>(GetProcAddress(module, name)));
    return function != nullptr;
}

} // namespace

std::string Files::At(const char* name) const {
    const std::u8string text = (folder / name).u8string();
    return {text.begin(), text.end()};
}

std::string Files::Missing() const {
    for (const char* name : kFiles) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(folder / name, error)) return name;
    }
    return {};
}

std::string LoadLibraryOfVoice(const Files& files, Library& library) {
    const std::filesystem::path folder = std::filesystem::absolute(files.folder) / "library";
    // First by its full path: Windows has an older onnxruntime.dll of its own.
    if (!Load(folder / "onnxruntime.dll")) return "The library of the voice cannot be loaded: onnxruntime.dll, error " + std::to_string(GetLastError());
    HMODULE module = Load(folder / "sherpa-onnx-c-api.dll");
    if (!module) return "The library of the voice cannot be loaded: sherpa-onnx-c-api.dll, error " + std::to_string(GetLastError());
    const bool isWhole = Take(module, "SherpaOnnxCreateVoiceActivityDetector", library.createDetector)
        && Take(module, "SherpaOnnxVoiceActivityDetectorAcceptWaveform", library.feedDetector) && Take(module, "SherpaOnnxVoiceActivityDetectorDetected", library.isSpeech)
        && Take(module, "SherpaOnnxVoiceActivityDetectorClear", library.clearDetector) && Take(module, "SherpaOnnxVoiceActivityDetectorReset", library.resetDetector)
        && Take(module, "SherpaOnnxCreateOfflineRecognizer", library.createRecognizer) && Take(module, "SherpaOnnxDestroyOfflineRecognizer", library.destroyRecognizer)
        && Take(module, "SherpaOnnxCreateOfflineStream", library.createSentence) && Take(module, "SherpaOnnxAcceptWaveformOffline", library.feedSentence)
        && Take(module, "SherpaOnnxDecodeOfflineStream", library.decodeSentence) && Take(module, "SherpaOnnxDestroyOfflineStream", library.destroySentence)
        && Take(module, "SherpaOnnxGetOfflineStreamResult", library.sentenceText) && Take(module, "SherpaOnnxDestroyOfflineRecognizerResult", library.destroyText);
    return isWhole ? std::string() : "The library of the voice is not the one that this editor knows. Download the voice again.";
}

} // namespace next::voice
