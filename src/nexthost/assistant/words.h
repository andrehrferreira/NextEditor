#pragma once
#include <string>
#include <string_view>

namespace next {

/// Small letters without accents and marks, and one space between two words, to compare what a person wrote or said.
std::string PlainWords(std::string_view text);

/// A sentence that the host understands by itself, so that it costs no request. Only a whole sentence is one: "stop the tests of Site"
/// is for the assistant.
struct SpokenWord {
    enum class Kind { None, Cancel, Stop, Mute, Confirm, Choose, Repeat, Open };
    Kind kind = Kind::None;
    /// What comes after "confirm", as PlainWords.
    std::string rest = {};
};
SpokenWord WordOf(std::string_view sentence);

} // namespace next
