#include "lsp/answers.h"
#include "lsp/json_read.h"
#include "lsp/protocol.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <cctype>

namespace next {
namespace {

constexpr std::size_t kMostWords = 2000;
constexpr std::size_t kMostLabel = 60;
constexpr std::size_t kMostDetail = 200;
constexpr std::size_t kMostInserted = 10000;
constexpr std::size_t kMostHover = 4000;
constexpr std::size_t kMostSignature = 2000;
constexpr std::size_t kMostChanges = 100;
constexpr std::size_t kMostPlaces = 1000;
constexpr int kSnippet = 2;

/// Without control characters and the signs that turn the direction of a text, which can show another text than there is.
std::string Clean(std::string_view text, std::size_t most, bool keepsLines = false) {
    std::string result;
    for (std::size_t at = 0; at < text.size();) {
        const auto first = static_cast<unsigned char>(text[at]);
        const std::size_t size = first < 0xC0 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
        const std::string_view letter = text.substr(at, size);
        at += size;
        if (first == '\n' || first == '\t') result += first == '\n' && keepsLines ? '\n' : ' ';
        else if (first < 0x20 || first == 0x7F) continue;
        else if (letter.size() == 2 && first == 0xC2 && static_cast<unsigned char>(letter[1]) < 0xA0) continue;
        else if ((letter >= "\xE2\x80\xAA" && letter <= "\xE2\x80\xAE") || (letter >= "\xE2\x81\xA6" && letter <= "\xE2\x81\xA9")) continue;
        else {
            if (result.size() + letter.size() > most) return result += "...";
            result += letter;
        }
    }
    return result;
}

/// As the buffer holds it. Nothing when it is too long, as a part of a change would be wrong.
std::optional<std::string> Inserted(const Json& json) {
    if (!json.is_string()) return {};
    const std::string text = AsShown(json.get_ref<const std::string&>(), IndentSize());
    std::string clean = Clean(text, kMostInserted, true);
    if (text.size() > kMostInserted) return {};
    return clean;
}

Position PlaceOf(const Json& json, const std::vector<std::string>& lines) {
    const int line = std::max(0, NumberOf(At(json, "line"), 0)), last = static_cast<int>(lines.size()) - 1;
    if (line > last) return {last, static_cast<int>(lines[static_cast<std::size_t>(last)].size())};
    return {line, BytesFromUnits(lines[static_cast<std::size_t>(line)], NumberOf(At(json, "character"), 0))};
}

/// The numbers of the protocol for the kinds of a suggestion.
SuggestionKind KindOf(int number) {
    switch (number) {
    case 2: case 3: case 4: return SuggestionKind::Function;
    case 7: case 8: case 13: case 22: case 25: return SuggestionKind::Type;
    case 9: return SuggestionKind::Library;
    case 14: return SuggestionKind::Keyword;
    default: return SuggestionKind::Word;
    }
}

std::optional<Suggestion> SuggestionFrom(const Json& item, const std::vector<std::string>& lines, Position at) {
    const std::string label = TextOf(At(item, "label"));
    if (label.empty() || NumberOf(At(item, "insertTextFormat"), 1) == kSnippet) return {};
    Suggestion word;
    const std::size_t start = label.find_first_not_of(' ');
    word.label = Clean(start == std::string::npos ? label : label.substr(start), kMostLabel);
    word.detail = Clean(TextOf(At(item, "detail")), kMostDetail);
    word.kind = KindOf(NumberOf(At(item, "kind"), 0));
    const Json &edit = At(item, "textEdit"), &filter = At(item, "filterText"), &own = At(item, "insertText");
    std::optional<std::string> text = Inserted(edit.is_object() ? At(edit, "newText") : own.is_string() ? own : At(item, "label"));
    if (!text) return {};
    word.text = std::move(*text);
    word.filter = Clean(filter.is_string() ? TextOf(filter) : label, kMostDetail);
    if (edit.is_object()) {
        const Position from = PlaceOf(At(At(edit, "range"), "start"), lines);
        if (from.line != at.line || from > at) return {};
        word.from = from;
    }
    const Json& more = At(item, "additionalTextEdits");
    if (!more.is_array()) return word;
    if (more.size() > kMostChanges) return {};
    for (const Json& each : more) {
        std::optional<std::string> added = Inserted(At(each, "newText"));
        if (!added) return {};
        word.more.push_back({PlaceOf(At(At(each, "range"), "start"), lines), PlaceOf(At(At(each, "range"), "end"), lines), std::move(*added)});
    }
    return word;
}

} // namespace

ServerSuggestions SuggestionsFrom(const Json& answer, const std::vector<std::string>& lines, Position at) {
    ServerSuggestions result;
    result.isWhole = At(answer, "isIncomplete") != true;
    const Json& items = answer.is_array() ? answer : At(answer, "items");
    if (!items.is_array()) return result;
    std::vector<std::pair<std::string, const Json*>> order;
    for (const Json& item : items) {
        const Json& sort = At(item, "sortText");
        order.emplace_back(TextOf(sort.is_string() ? sort : At(item, "label")), &item);
    }
    std::ranges::stable_sort(order, {}, &std::pair<std::string, const Json*>::first);
    if (order.size() > kMostWords) result.isWhole = false;
    for (const auto& [sort, item] : order) {
        if (result.words.size() == kMostWords) break;
        if (std::optional<Suggestion> word = SuggestionFrom(*item, lines, at)) result.words.push_back(std::move(*word));
    }
    return result;
}

std::string HoverFrom(const Json& answer) {
    const auto textOf = [](const Json& json) { return TextOf(json.is_object() ? At(json, "value") : json); };
    const Json& contents = At(answer, "contents");
    std::string all;
    if (contents.is_array())
        for (const Json& each : contents) all += (all.empty() ? "" : "\n\n") + textOf(each);
    else all = textOf(contents);
    std::string text;
    for (std::size_t at = 0; at < all.size() && text.size() <= kMostHover;) {
        const std::size_t end = std::min(all.find('\n', at), all.size());
        const std::string_view line = std::string_view(all).substr(at, end - at);
        if (!line.starts_with("```")) (text += line) += '\n'; // the fence of a code in Markdown
        at = end + 1;
    }
    text = Clean(text, kMostHover, true);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
    return text.erase(0, std::min(text.find_first_not_of(" \n"), text.size()));
}

std::optional<CodeSignature> SignatureFrom(const Json& answer) {
    const Json& all = At(answer, "signatures");
    if (!all.is_array() || all.empty()) return {};
    const Json& chosen = all[static_cast<std::size_t>(std::clamp(NumberOf(At(answer, "activeSignature"), 0), 0, static_cast<int>(all.size()) - 1))];
    const std::string label = TextOf(At(chosen, "label"));
    if (label.empty() || label.size() > kMostSignature) return {};
    std::size_t from = 0, to = 0;
    const Json& parameters = At(chosen, "parameters");
    if (const int active = NumberOf(At(chosen, "activeParameter"), NumberOf(At(answer, "activeParameter"), 0)); parameters.is_array() && active >= 0 && active < static_cast<int>(parameters.size())) {
        const Json& name = At(parameters[static_cast<std::size_t>(active)], "label");
        if (name.is_array() && name.size() == 2) {
            from = static_cast<std::size_t>(BytesFromUnits(label, NumberOf(name[0], 0)));
            to = std::max(from, static_cast<std::size_t>(BytesFromUnits(label, NumberOf(name[1], 0))));
        } else if (const std::size_t found = name.is_string() ? label.find(TextOf(name), std::min(label.find('('), label.size())) : std::string::npos; found != std::string::npos) from = found, to = found + TextOf(name).size();
    }
    CodeSignature result;
    result.text = Clean(label.substr(0, from), kMostSignature), result.from = result.text.size();
    result.text += Clean(label.substr(from, to - from), kMostSignature), result.to = result.text.size();
    result.text += Clean(label.substr(to), kMostSignature);
    return result;
}

std::vector<ServerPlace> PlacesFrom(const Json& answer) {
    std::vector<ServerPlace> places;
    const auto take = [&](const Json& json) {
        const bool isLink = At(json, "targetUri").is_string();
        const std::string path = PathOfAddress(TextOf(At(json, isLink ? "targetUri" : "uri")));
        if (!IsOnThisComputer(path)) return;
        const Json& start = At(At(json, isLink ? "targetSelectionRange" : "range"), "start");
        places.push_back({PathFrom(path).lexically_normal(), std::max(0, NumberOf(At(start, "line"), 0)), std::max(0, NumberOf(At(start, "character"), 0))});
    };
    if (!answer.is_array()) take(answer);
    else
        for (const Json& each : answer) {
            if (places.size() == kMostPlaces) break;
            take(each);
        }
    return places;
}

} // namespace next
