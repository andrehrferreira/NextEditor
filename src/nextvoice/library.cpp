#include "nextvoice/library.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace next::voice {

namespace {

#ifdef _WIN32
constexpr const char* kFiles[] = {
    "library/onnxruntime.dll", "library/sherpa-onnx-c-api.dll", "silence/silero_vad.onnx",
    "text/encoder.int8.onnx", "text/encoder.int8.weights", "text/decoder.int8.onnx", "text/joiner.int8.onnx", "text/tokens.txt", "text/ort.config",
};
using LibHandle = HMODULE;
LibHandle Load(const std::filesystem::path& file) {
    return LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
template <typename Function>
bool Take(LibHandle module, const char* name, Function& function) {
    function = reinterpret_cast<Function>(reinterpret_cast<void (*)()>(GetProcAddress(module, name)));
    return function != nullptr;
}
#else
constexpr const char* kFiles[] = {
    "library/libonnxruntime.so", "library/libsherpa-onnx-c-api.so", "silence/silero_vad.onnx",
    "text/encoder.int8.onnx", "text/encoder.int8.weights", "text/decoder.int8.onnx", "text/joiner.int8.onnx", "text/tokens.txt", "text/ort.config",
};
using LibHandle = void*;
LibHandle Load(const std::filesystem::path& file) {
    return ::dlopen(file.c_str(), RTLD_NOW | RTLD_GLOBAL);
}
template <typename Function>
bool Take(LibHandle module, const char* name, Function& function) {
    function = reinterpret_cast<Function>(::dlsym(module, name));
    return function != nullptr;
}
#endif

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
#ifdef _WIN32
    if (!Load(folder / "onnxruntime.dll")) return "The library of the voice cannot be loaded: onnxruntime.dll, error " + std::to_string(GetLastError());
    LibHandle module = Load(folder / "sherpa-onnx-c-api.dll");
    if (!module) return "The library of the voice cannot be loaded: sherpa-onnx-c-api.dll, error " + std::to_string(GetLastError());
#else
    if (!Load(folder / "libonnxruntime.so")) return "The library of the voice cannot be loaded: libonnxruntime.so";
    LibHandle module = Load(folder / "libsherpa-onnx-c-api.so");
    if (!module) return "The library of the voice cannot be loaded: libsherpa-onnx-c-api.so";
#endif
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
