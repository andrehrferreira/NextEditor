#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace next {

/// Small letters without accents and marks, and one space between two words, to compare what a person wrote or said.
std::string PlainWords(std::string_view text);

/// A sentence that the host understands by itself, so that it costs no request. Only a whole sentence is one: "stop the tests of Site"
/// is for the assistant.
struct SpokenWord {
    enum class Kind { None, Cancel, Stop, Mute, Confirm, Allow, Choose, Repeat, Open, Windows };
    Kind kind = Kind::None;
    /// What comes after "confirm" or "allow", as PlainWords, or the digit of a choice.
    std::string rest = {};
};
SpokenWord WordOf(std::string_view sentence);
/// The same for what the voice heard, which also has "allow" with a project, and numbers as words: "option two".
SpokenWord HeardWordOf(std::string_view sentence);
/// The digit for a word of PlainWords such as "dois" or "two", from 1 to 9. Nothing for any other word.
std::optional<std::string> DigitOf(std::string_view word);

/// If a text speaks of something that needs the click or the key of the person: push, publish, delete, money and permissions, and
/// the words of `more`, with commas between them. Each stands for all the words that begin like it.
bool NeedsConfirm(std::string_view text, std::string_view more);
/// If a text has this name in it, as whole words.
bool HasName(std::string_view text, std::string_view name);

} // namespace next
