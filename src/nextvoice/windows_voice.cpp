#include "nextvoice/windows_voice.h"
#include "nextvoice/com.h"
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <cstdio>
#include <iterator>
#include <windows.h>

#include <ole2.h>
#include <sapi.h>

namespace next::voice {

namespace {

// Windows 11 keeps its voices in two places: those of the narrator, among them Daniel, and the older ones.
constexpr const wchar_t* kPlaces[] = {L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices", L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech\\Voices"};
constexpr GUID kIsWave{0xC31ADBAE, 0x527F, 0x4FF5, {0xA2, 0x30, 0xF6, 0x2B, 0xB6, 0x1F, 0xF7, 0x0C}}; // SPDFID_WaveFormatEx
constexpr ULONG kLooksForStop = 20;                                                                // milliseconds

std::wstring Wide(const std::string& text) {
    std::wstring wide(text.size(), 0);
    wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
    return wide;
}

std::wstring Attribute(ISpObjectToken* token, const wchar_t* name) {
    Com<ISpDataKey> attributes;
    wchar_t* value = nullptr;
    if (FAILED(token->OpenKey(L"Attributes", attributes.Place())) || FAILED(attributes->GetStringValue(name, &value))) return {};
    std::wstring text = value;
    CoTaskMemFree(value);
    std::ranges::transform(text, text.begin(), [](wchar_t letter) { return static_cast<wchar_t>(std::towlower(letter)); });
    return text;
}

Com<ISpObjectToken> Choose(const std::string& name) {
    std::wstring wanted = Wide(name);
    std::ranges::transform(wanted, wanted.begin(), [](wchar_t letter) { return static_cast<wchar_t>(std::towlower(letter)); });
    wchar_t language[8]; // "416" for Portuguese of Brazil
    std::swprintf(language, std::size(language), L"%x", GetUserDefaultUILanguage());
    Com<ISpObjectToken> chosen;
    for (const wchar_t* place : kPlaces) {
        Com<ISpObjectTokenCategory> category;
        Com<IEnumSpObjectTokens> tokens;
        if (FAILED(CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_ALL, __uuidof(ISpObjectTokenCategory), reinterpret_cast<void**>(category.Place())))) break;
        if (FAILED(category->SetId(place, FALSE)) || FAILED(category->EnumTokens(nullptr, nullptr, tokens.Place()))) continue;
        while (true) {
            Com<ISpObjectToken> token;
            if (tokens->Next(1, token.Place(), nullptr) != S_OK) break;
            if (!wanted.empty() && Attribute(token.Get(), L"Name") == wanted) return token;
            if (!chosen && Attribute(token.Get(), L"Language").starts_with(language)) chosen = std::move(token);
        }
    }
    return chosen;
}

} // namespace

WindowsVoice::WindowsVoice(const std::string& name) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return;
    if (FAILED(CoCreateInstance(__uuidof(SpVoice), nullptr, CLSCTX_ALL, __uuidof(ISpVoice), reinterpret_cast<void**>(&m_voice)))) return;
    if (const Com<ISpObjectToken> token = Choose(name)) m_voice->SetVoice(token.Get());
}

WindowsVoice::~WindowsVoice() {
    if (m_voice) m_voice->Release();
}

Sound WindowsVoice::Say(const std::string& text, const std::atomic<bool>& stop) {
    Com<IStream> memory;
    Com<ISpStream> output;
    const WAVEFORMATEX format{.wFormatTag = WAVE_FORMAT_PCM, .nChannels = 1, .nSamplesPerSec = kRate, .nAvgBytesPerSec = kRate * 2, .nBlockAlign = 2, .wBitsPerSample = 16, .cbSize = 0};
    if (!m_voice || FAILED(CreateStreamOnHGlobal(nullptr, TRUE, memory.Place()))) return {};
    if (FAILED(CoCreateInstance(__uuidof(SpStream), nullptr, CLSCTX_ALL, __uuidof(ISpStream), reinterpret_cast<void**>(output.Place())))) return {};
    if (FAILED(output->SetBaseStream(memory.Get(), kIsWave, &format)) || FAILED(m_voice->SetOutput(output.Get(), FALSE))) return {};
    // The text is only text. Without this, one that begins with "<" gives orders to the voice, and could name a file to play.
    if (FAILED(m_voice->Speak(Wide(text).c_str(), SPF_ASYNC | SPF_IS_NOT_XML, nullptr))) return {};
    while (m_voice->WaitUntilDone(kLooksForStop) == S_FALSE)
        if (stop) m_voice->Speak(nullptr, SPF_ASYNC | SPF_PURGEBEFORESPEAK, nullptr);
    m_voice->SetOutput(nullptr, FALSE);

    STATSTG size{};
    HGLOBAL bytes = nullptr;
    if (FAILED(memory->Stat(&size, STATFLAG_NONAME)) || FAILED(GetHGlobalFromStream(memory.Get(), &bytes))) return {};
    Sound sound(static_cast<size_t>(size.cbSize.QuadPart) / 2);
    if (const auto* samples = static_cast<const int16_t*>(GlobalLock(bytes))) {
        std::ranges::transform(samples, samples + sound.size(), sound.begin(), [](int16_t sample) { return static_cast<float>(sample) / 32768.0f; });
        GlobalUnlock(bytes);
    }
    return sound;
}

} // namespace next::voice
