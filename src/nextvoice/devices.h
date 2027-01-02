#pragma once
#include "nextvoice/sound.h"
#include <chrono>
#include <string>
#ifdef _WIN32
#include "nextvoice/com.h"
#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#endif

namespace next::voice {

/// The microphone that the OS has as the default one. Follows it when the person chooses another or pulls it out.
class WindowsMicrophone : public Microphone {
public:
    WindowsMicrophone();
#if !defined(_WIN32)
    ~WindowsMicrophone() override;
#endif
    MicrophoneIs Read(Sound& sound) override;

private:
    void Open();
#ifdef _WIN32
    /// False when the microphone is gone.
    bool Drain(Sound& sound);

    Com<IMMDeviceEnumerator> m_devices;
    Com<IAudioClient> m_client;
    Com<IAudioCaptureClient> m_capture;
    std::wstring m_device;
#else
    void* m_stream = nullptr;
#endif
    std::chrono::steady_clock::time_point m_looked;
};

/// The loudspeakers that the OS has as the default ones when the sentence begins.
class WindowsLoudspeaker : public Loudspeaker {
public:
    void Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) override;
};

} // namespace next::voice
