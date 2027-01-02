#pragma once
#include <format>
#include <string>

namespace next {

class HostBase;

/// A sentence of the program: the bar shows the English one, and the voice says the one of its language.
struct Phrase {
    std::string english, portuguese;

    bool IsEmpty() const { return english.empty(); }
    /// Goes on with another sentence.
    Phrase& operator+=(const Phrase& more);
};

/// The same values in the format of each language.
template <typename... Values>
Phrase Both(std::format_string<const Values&...> english, std::format_string<const Values&...> portuguese, const Values&... values) {
    return {std::format(english, values...), std::format(portuguese, values...)};
}

/// If the voice of the settings speaks Portuguese, so that no voice reads the sentences of another language. It is the voice that
/// nextvoice.exe takes: see Choose in src/nextvoice/windows_voice.cpp.
bool SpeaksPortuguese(const HostBase& host);

} // namespace next
