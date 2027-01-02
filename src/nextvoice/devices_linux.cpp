#if !defined(_WIN32)
#include "nextvoice/devices.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <thread>

namespace next::voice {

namespace {

constexpr auto kRetry = std::chrono::seconds(1);
constexpr auto kReadWait = std::chrono::milliseconds(100);
constexpr auto kPlayPoll = std::chrono::milliseconds(20);

void EnsureAudio() {
    static const bool ok = SDL_InitSubSystem(SDL_INIT_AUDIO);
    (void)ok;
}

} // namespace

WindowsMicrophone::WindowsMicrophone() : m_looked(std::chrono::steady_clock::now() - kRetry) {
    EnsureAudio();
    Open();
}

WindowsMicrophone::~WindowsMicrophone() {
    if (m_stream) {
        SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(m_stream));
        m_stream = nullptr;
    }
}

void WindowsMicrophone::Open() {
    if (m_stream) {
        SDL_DestroyAudioStream(static_cast<SDL_AudioStream*>(m_stream));
        m_stream = nullptr;
    }
    m_looked = std::chrono::steady_clock::now();
    const SDL_AudioSpec want{SDL_AUDIO_F32, 1, kRate};
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &want, nullptr, nullptr);
    if (!stream) return;
    SDL_ResumeAudioStreamDevice(stream);
    m_stream = stream;
}

MicrophoneIs WindowsMicrophone::Read(Sound& sound) {
    sound.clear();
    if (!m_stream) {
        if (std::chrono::steady_clock::now() - m_looked >= kRetry) Open();
        if (!m_stream) {
            std::this_thread::sleep_for(kReadWait);
            return MicrophoneIs::Missing;
        }
    }
    std::this_thread::sleep_for(kReadWait);
    auto* stream = static_cast<SDL_AudioStream*>(m_stream);
    const int avail = SDL_GetAudioStreamAvailable(stream);
    if (avail < 0) {
        Open();
        return MicrophoneIs::Missing;
    }
    if (avail > 0) {
        const size_t samples = static_cast<size_t>(avail) / sizeof(float);
        sound.resize(samples);
        const int got = SDL_GetAudioStreamData(stream, sound.data(), static_cast<int>(samples * sizeof(float)));
        if (got < 0) {
            sound.clear();
            Open();
            return MicrophoneIs::Missing;
        }
        sound.resize(static_cast<size_t>(got) / sizeof(float));
    }
    return MicrophoneIs::There;
}

void WindowsLoudspeaker::Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) {
    played = 0;
    if (sound.empty() || stop) return;
    EnsureAudio();
    const SDL_AudioSpec want{SDL_AUDIO_F32, 1, kRate};
    SDL_AudioStream* stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &want, nullptr, nullptr);
    if (!stream) return;
    SDL_PutAudioStreamData(stream, sound.data(), static_cast<int>(sound.size() * sizeof(float)));
    SDL_FlushAudioStream(stream);
    SDL_ResumeAudioStreamDevice(stream);

    const size_t totalBytes = sound.size() * sizeof(float);
    while (!stop) {
        const int queued = SDL_GetAudioStreamQueued(stream);
        if (queued <= 0) break;
        const size_t remaining = static_cast<size_t>(queued);
        played = remaining < totalBytes ? (totalBytes - remaining) / sizeof(float) : 0;
        std::this_thread::sleep_for(kPlayPoll);
    }
    if (!stop) played = sound.size();
    SDL_DestroyAudioStream(stream);
}

} // namespace next::voice
#endif
