#include "nexthost/assistant/words.h"
#include <algorithm>
#include <utility>
#include <vector>

namespace next {
namespace {

using Kind = SpokenWord::Kind;

const std::vector<std::pair<Kind, std::vector<std::string_view>>> kWords = { // an initializer_list inside of another one ends before it is read
    {Kind::Cancel, {"cancela", "cancelar", "cancele", "cancela isso", "cancela a ordem", "nao envia", "nao envie", "cancel", "cancel it", "cancel that", "cancel the order", "do not send", "dont send"}},
    {Kind::Stop, {"para", "pare", "parar", "chega", "stop", "stop it"}},
    {Kind::Mute, {"mudo", "fica mudo", "silencio", "mute", "silence"}},
    {Kind::Repeat, {"repete", "repita", "repetir", "repeat", "repeat that", "say that again"}},
    {Kind::Open, {"abre", "abre a barra", "abrir a barra", "mostra a barra", "open", "open the bar", "show the bar"}},
};
constexpr std::string_view kConfirm[] = {"confirma", "confirmo", "confirmar", "confirm"};
constexpr std::string_view kChoose[] = {"opcao ", "escolho ", "option ", "choose "};

/// The letter without its accent, for U+00C0 to U+00FF. The others stay as they are.
constexpr std::string_view kLatin = "aaaaaa*ceeeeiiii*nooooo*ouuuuy**aaaaaa*ceeeeiiii*nooooo*ouuuuy*y";

} // namespace

std::string PlainWords(std::string_view text) {
    std::string plain;
    const auto space = [&] {
        if (!plain.empty() && plain.back() != ' ') plain += ' ';
    };
    for (size_t i = 0; i < text.size(); ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        const auto next = static_cast<unsigned char>(i + 1 < text.size() ? text[i + 1] : 0);
        if (byte == 0xC3 && next >= 0x80 && next < 0xC0 && kLatin[next - 0x80] != '*') plain += kLatin[next - 0x80], ++i;
        else if (byte == 0xCC || (byte == 0xCD && next < 0xB0)) ++i; // an accent that is a letter of its own
        else if (byte == '\'') continue;
        else if (byte >= 0x80 || (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9')) plain += text[i];
        else if (byte >= 'A' && byte <= 'Z') plain += static_cast<char>(byte - 'A' + 'a');
        else space();
    }
    if (plain.ends_with(' ')) plain.pop_back();
    return plain;
}

SpokenWord WordOf(std::string_view sentence) {
    const std::string plain = PlainWords(sentence);
    for (const auto& [kind, sentences] : kWords)
        if (std::ranges::contains(sentences, std::string_view(plain))) return {kind};
    for (const std::string_view each : kConfirm) {
        if (plain == each) return {Kind::Confirm};
        if (plain.starts_with(each) && plain[each.size()] == ' ') return {Kind::Confirm, plain.substr(each.size() + 1)};
    }
    for (const std::string_view each : kChoose)
        if (plain.starts_with(each) && plain.size() == each.size() + 1 && plain.back() >= '1' && plain.back() <= '9') return {Kind::Choose};
    return {};
}

} // namespace next
