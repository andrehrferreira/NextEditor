#pragma once
#include "nextvoice/sound.h"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace next::voice {

/// Says one sentence after the other with a voice of Windows, and knows when the name is among its own words.
class Speaker {
public:
    Speaker(Loudspeaker& loudspeaker, std::string name, std::string voice, std::function<void(int64_t id)> spoke);
    ~Speaker();

    void Say(int64_t id, std::string text);
    /// Stops at once, and drops what waits.
    void Hush();
    /// Nothing new begins while the person speaks.
    void Hold(bool isHeld);

    /// Also for a moment after the end, while the room still sounds.
    bool IsSpeaking();
    /// The name is in the sentence that it says now or said last, so the microphone may hear it from there.
    bool SaysName();

private:
    struct Sentence {
        int64_t id = 0;
        std::string text;
    };
    void Run(const std::string& voice);

    Loudspeaker& m_loudspeaker;
    const std::string m_name;
    std::function<void(int64_t)> m_spoke;
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::deque<Sentence> m_waits;
    bool m_isHeld = false, m_isEnding = false, m_isPlaying = false, m_saysName = false;
    std::atomic<bool> m_stop = false;
    std::atomic<size_t> m_played = 0;
    std::chrono::steady_clock::time_point m_ended;
    std::thread m_thread;
};

} // namespace next::voice
