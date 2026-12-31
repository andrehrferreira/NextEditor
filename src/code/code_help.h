#pragma once
#include "code/text_buffer.h"
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// What a suggestion names, for its picture.
enum class SuggestionKind { Word, Keyword, Library, Function, Type };

/// A word that can go in the place of what the person began to type.
struct Suggestion {
    std::string label;
    /// What goes in the text.
    std::string text;
    std::string detail;
    /// What the letters of the person are compared with.
    std::string filter;
    SuggestionKind kind = SuggestionKind::Word;
    /// Where the word that it replaces begins. Only a language server says it.
    std::optional<Position> from;
    /// Other changes that go with it, such as the line that includes a header.
    std::vector<TextChange> more;
};

/// How a function is called, with the part of the text that is the parameter at the cursor.
struct CodeSignature {
    std::string text;
    std::size_t from = 0;
    std::size_t to = 0;
};

/// What a view wants to know of a language server. An answer names the number, and one to an older question is not taken.
struct CodeQuestion {
    enum class Kind { Suggestions, Hover, Definition, Signature, References, Format, Rename };
    static constexpr std::size_t kKinds = 7;
    Kind kind = Kind::Suggestions;
    int number = 0;
    int revision = 0;
    Position at;
    /// The letter that asked. Empty when it was a key, the mouse, or a signature that goes on.
    std::string letter;
    /// The new one, only of a rename.
    std::string name;
};

} // namespace next
