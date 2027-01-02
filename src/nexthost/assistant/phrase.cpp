#include "nexthost/assistant/phrase.h"
#include "nexthost/part.h"
#include "platform/files.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

#ifdef _WIN32
/// Where Windows has its voices, as in src/nextvoice/windows_voice.cpp.
constexpr const wchar_t* kPlaces[] = {LR"(SOFTWARE\Microsoft\Speech_OneCore\Voices\Tokens)", LR"(SOFTWARE\Microsoft\Speech\Voices\Tokens)"};
constexpr const wchar_t* kChosen = LR"(Software\Microsoft\Speech\Voices)";
constexpr DWORD kLongestText = 512; // letters

std::wstring Value(HKEY root, const std::wstring& key, const wchar_t* name) {
    wchar_t text[kLongestText];
    DWORD size = sizeof text;
    return RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? text : L"";
}

/// The language of the voice with this name, or without one of the first voice in the language of Windows. Empty when there is none.
std::wstring LanguageOf(const std::wstring& name) {
    const std::wstring own = std::format(L"{:x}", GetUserDefaultUILanguage());
    for (const wchar_t* place : kPlaces) {
        HKEY tokens = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, place, 0, KEY_READ, &tokens) != ERROR_SUCCESS) continue;
        std::wstring found;
        wchar_t token[kLongestText];
        for (DWORD i = 0, size = kLongestText; found.empty() && RegEnumKeyExW(tokens, i, token, &size, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++i, size = kLongestText) {
            const std::wstring about = std::format(L"{}\\{}\\Attributes", place, token), language = Value(HKEY_LOCAL_MACHINE, about, L"Language");
            if (name.empty() ? language.starts_with(own) : lstrcmpiW(Value(HKEY_LOCAL_MACHINE, about, L"Name").c_str(), name.c_str()) == 0) found = language;
        }
        RegCloseKey(tokens);
        if (!found.empty()) return found;
    }
    return {};
}

/// Of the voice that Windows uses when no other one is wanted.
std::wstring LanguageOfChosen() {
    const std::wstring id = Value(HKEY_CURRENT_USER, kChosen, L"DefaultTokenId");
    const size_t cut = id.find(L'\\');
    return cut == std::wstring::npos ? L"" : Value(id.starts_with(L"HKEY_CURRENT_USER") ? HKEY_CURRENT_USER : HKEY_LOCAL_MACHINE, id.substr(cut + 1) + L"\\Attributes", L"Language");
}
#endif

} // namespace

Phrase& Phrase::operator+=(const Phrase& more) {
    if (!more.IsEmpty() && !IsEmpty()) english += " ", portuguese += " ";
    english += more.english, portuguese += more.portuguese;
    return *this;
}

bool SpeaksPortuguese(const HostBase& host) {
    if (const std::string language = host.Voice().language; !language.empty()) return language == "pt";
#ifdef _WIN32
    const std::wstring name = PathFrom(host.SettingText("assistant.voice-name")).wstring();
    std::wstring language = LanguageOf(name);
    if (language.empty() && !name.empty()) language = LanguageOf(L"");
    if (language.empty()) language = LanguageOfChosen();
    return language.starts_with(L"416") || language.starts_with(L"816"); // of Brazil and of Portugal
#else
    for (const char* var : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
        if (const char* val = std::getenv(var); val && val[0]) {
            std::string lang(val);
            return lang.starts_with("pt") || lang.starts_with("PT");
        }
    }
    return false;
#endif
}

} // namespace next
