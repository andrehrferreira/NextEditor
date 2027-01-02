#pragma once
#include "nextvoice/library.h"
#include "nextvoice/sound.h"
#include <chrono>
#include <future>
#include <optional>
#include <span>
#include <string>

namespace next::voice {

struct Text {
    std::string text;
    float confidence = 0; // from 0 to 1, how sure the model was of its words
};

/// Turns a sentence into text. Its model takes about 800 MB, so it is in the memory only while people speak and for some minutes more.
class TextMaker {
public:
    TextMaker(const Library& library, const Files& files, double restSeconds) : m_library(library), m_files(files), m_rest(restSeconds) {}
    ~TextMaker() { Unload(); }
    TextMaker(const TextMaker&) = delete;
    TextMaker& operator=(const TextMaker&) = delete;

    /// Begins to load the model, and comes back at once.
    void Warm();
    /// Waits for the model when it is not ready. Nothing when the model cannot be read.
    std::optional<Text> Read(std::span<const float> sound);
    bool IsBroken() const { return m_isBroken; }
    /// Takes the model out of the memory when nobody needed it for so long.
    void RestWhenIdle();

private:
    using Recognizer = const SherpaOnnxOfflineRecognizer*;
    Recognizer Load() const;
    void Unload();

    const Library& m_library;
    const Files& m_files;
    const std::chrono::duration<double> m_rest;
    std::shared_future<Recognizer> m_recognizer;
    std::chrono::steady_clock::time_point m_used;
    bool m_isBroken = false; // the model cannot be read
};

} // namespace next::voice
