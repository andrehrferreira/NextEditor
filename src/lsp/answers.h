#pragma once
#include "code/code_help.h"
#include "platform/json_text.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace next {

// The answers of a language server as the editor shows them. They are data of a stranger: each text has a limit and no signs that
// the person would not see, and what does not follow the protocol is left out.

struct ServerSuggestions {
    std::vector<Suggestion> words;
    bool isWhole = true;
};
/// `lines` is the text that was asked about, and `at` the place of the cursor in it.
ServerSuggestions SuggestionsFrom(const Json& answer, const std::vector<std::string>& lines, Position at);
std::string HoverFrom(const Json& answer);
std::optional<CodeSignature> SignatureFrom(const Json& answer);

/// A place in a file of this computer, with the units of the protocol.
struct ServerPlace {
    std::filesystem::path file;
    int line = 0;
    int units = 0;
};
/// Without the places that are no file with a letter of a drive: opening one of another computer would give it the name and the password
/// hash of the person.
std::vector<ServerPlace> PlacesFrom(const Json& answer);

} // namespace next
