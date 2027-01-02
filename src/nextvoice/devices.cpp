#include "nextvoice/devices.h"
#include <algorithm>
#include <cstdint>

namespace next::voice {

namespace {

constexpr REFERENCE_TIME kSecond = 10'000'000;
constexpr DWORD kPiece = 100, kPlayStep = 20;         // milliseconds
constexpr auto kLooks = std::chrono::seconds(2);      // for another default device
constexpr WAVEFORMATEX kFormat{.wFormatTag = WAVE_FORMAT_IEEE_FLOAT, .nChannels = 1, .nSamplesPerSec = kRate, .nAvgBytesPerSec = kRate * 4, .nBlockAlign = 4, .wBitsPerSample = 32, .cbSize = 0};
constexpr DWORD kConverts = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;

Com<IMMDeviceEnumerator> Devices() {
    Com<IMMDeviceEnumerator> devices;
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(devices.Place()));
    return devices;
}

std::wstring IdOf(IMMDevice* device) {
    wchar_t* id = nullptr;
    if (FAILED(device->GetId(&id))) return {};
    std::wstring text = id;
    CoTaskMemFree(id);
    return text;
}

/// Opens the device in the format of this program: Windows converts.
Com<IAudioClient> Client(IMMDevice* device, REFERENCE_TIME length) {
    Com<IAudioClient> client;
    if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(client.Place())))) return {};
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, kConverts, length, 0, &kFormat, nullptr))) return {};
    return client;
}

} // namespace

WindowsMicrophone::WindowsMicrophone() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    m_devices = Devices();
}

void WindowsMicrophone::Open() {
    const auto now = std::chrono::steady_clock::now();
    if (now - m_looked < kLooks) return;
    m_looked = now;
    Com<IMMDevice> device;
    if (!m_devices || FAILED(m_devices->GetDefaultAudioEndpoint(eCapture, eConsole, device.Place()))) {
        m_capture.Drop();
        m_client.Drop();
        return;
    }
    std::wstring id = IdOf(device.Get());
    if (m_capture && id == m_device) return;
    m_capture.Drop();
    // Long enough for the seconds in which the model of the text is loaded and nobody takes the sound.
    m_client = Client(device.Get(), 5 * kSecond);
    if (!m_client || FAILED(m_client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void**>(m_capture.Place())))) return;
    if (FAILED(m_client->Start())) m_capture.Drop();
    m_device = std::move(id);
}

bool WindowsMicrophone::Drain(Sound& sound) {
    UINT32 next = 0;
    HRESULT result = m_capture->GetNextPacketSize(&next);
    while (SUCCEEDED(result) && next) {
        BYTE* data = nullptr;
        UINT32 count = 0;
        DWORD flags = 0;
        result = m_capture->GetBuffer(&data, &count, &flags, nullptr, nullptr);
        if (result != S_OK) break; // empty, or gone
        const auto* samples = reinterpret_cast<const float*>(data);
        if (flags & AUDCLNT_BUFFERFLAGS_SILENT) sound.resize(sound.size() + count);
        else sound.insert(sound.end(), samples, samples + count);
        m_capture->ReleaseBuffer(count);
        result = m_capture->GetNextPacketSize(&next);
    }
    return SUCCEEDED(result);
}

MicrophoneIs WindowsMicrophone::Read(Sound& sound) {
    sound.clear();
    Open();
    Sleep(kPiece);
    if (m_capture && !Drain(sound)) m_capture.Drop();
    return m_capture ? MicrophoneIs::There : MicrophoneIs::Missing;
}

void WindowsLoudspeaker::Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const Com<IMMDeviceEnumerator> devices = Devices();
    Com<IMMDevice> device;
    Com<IAudioRenderClient> render;
    UINT32 room = 0;
    if (!devices || FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, device.Place()))) return;
    const Com<IAudioClient> client = Client(device.Get(), kSecond / 2);
    if (!client || FAILED(client->GetBufferSize(&room)) || FAILED(client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(render.Place())))) return;
    size_t given = 0;
    for (bool isStarted = false; !stop; Sleep(kPlayStep)) {
        UINT32 waits = 0;
        if (FAILED(client->GetCurrentPadding(&waits))) return; // pulled out: the rest of the sentence is lost
        played = given - std::min<size_t>(given, waits);
        if (given == sound.size() && !waits) return;
        const auto count = static_cast<UINT32>(std::min<size_t>(room - waits, sound.size() - given));
        BYTE* data = nullptr;
        if (count && SUCCEEDED(render->GetBuffer(count, &data))) {
            std::copy_n(sound.begin() + static_cast<ptrdiff_t>(given), count, reinterpret_cast<float*>(data));
            render->ReleaseBuffer(count, 0);
            given += count;
        }
        if (!isStarted && FAILED(client->Start())) return;
        isStarted = true;
    }
    client->Stop(); // what is in the buffer is not heard any more
}

} // namespace next::voice
