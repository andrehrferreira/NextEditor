#pragma once
#include "nextvoice/com.h"
#include "nextvoice/sound.h"
#include <chrono>
#include <string>
#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>

namespace next::voice {

/// The microphone that Windows has as the default one. Follows it when the person chooses another or pulls it out.
/// For the thread that made it only, as all of Windows here.
class WindowsMicrophone : public Microphone {
public:
    WindowsMicrophone();
    MicrophoneIs Read(Sound& sound) override;

private:
    void Open();
    /// False when the microphone is gone.
    bool Drain(Sound& sound);

    Com<IMMDeviceEnumerator> m_devices;
    Com<IAudioClient> m_client;
    Com<IAudioCaptureClient> m_capture;
    std::wstring m_device;
    std::chrono::steady_clock::time_point m_looked;
};

/// The loudspeakers that Windows has as the default ones when the sentence begins.
class WindowsLoudspeaker : public Loudspeaker {
public:
    void Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) override;
};

} // namespace next::voice
