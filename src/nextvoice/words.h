#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next::voice {

/// The words of a text in small letters without accents: "Olá, Jarvis!" gives "ola" and "jarvis". Russian letters become Latin ones,
/// because the model of the text writes a name that stands alone so at times.
std::vector<std::string> Words(const std::string& text);
/// What the text says after the name, as it came, empty when it is the name only. Nothing when it does not begin with the name. Names
/// that sound the same in Portuguese are the same, as "Javes" and "Jarvis", and a word that calls may stand before, as in "Ei, Jarvis".
std::optional<std::string> AfterName(const std::string& text, const std::string& name);
/// The same where the name was heard already: a third of its letters may be others.
std::optional<std::string> AfterKnownName(const std::string& text, const std::string& name);
/// The same where the name may stand at any place, and the first one counts.
std::optional<std::string> AfterNameInside(const std::string& text, const std::string& name);

/// How many letters have to change to make one of the other.
size_t Distance(std::string_view a, std::string_view b);
/// How a word sounds in the Portuguese of Brazil, roughly: "jarvis", "Djarvis", "jarves" and "javes" give the same. An "r" at the end of
/// a syllable is weak, and "e" and "i", or "o" and "u", are one where the voice does not rest.
std::string SoundOf(std::string_view word);

} // namespace next::voice
