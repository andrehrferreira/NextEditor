#include "nexthost/assistant/words.h"
#include <algorithm>
#include <ranges>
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
    {Kind::Windows, {"como ta", "como esta", "como ta indo", "como esta indo", "como tao as coisas", "como estao as coisas", "como ta o andamento", "como esta o andamento", "como estao os projetos", "como tao os projetos", "andamento", "o que ta rodando", "o que esta rodando", "status",
                     "how is it going", "hows it going", "how are they going", "how are the projects", "what is running", "whats running", "what is going on", "whats going on"}},
};
constexpr std::string_view kConfirm[] = {"confirma", "confirmo", "confirmar", "confirm"};
constexpr std::string_view kAllow[] = {"permite ", "permito ", "permitir ", "allow "};
constexpr std::string_view kChoose[] = {"", "opcao ", "escolho ", "option ", "choose "};

constexpr std::pair<std::string_view, char> kNumbers[] = {
    {"um", '1'}, {"uma", '1'}, {"dois", '2'}, {"duas", '2'}, {"tres", '3'}, {"quatro", '4'}, {"cinco", '5'}, {"seis", '6'}, {"sete", '7'}, {"oito", '8'}, {"nove", '9'},
    {"one", '1'}, {"two", '2'}, {"three", '3'}, {"four", '4'}, {"five", '5'}, {"six", '6'}, {"seven", '7'}, {"eight", '8'}, {"nine", '9'},
};

/// Beginnings of words, as PlainWords. No setting takes one away. With a space after it, one is a whole word.
constexpr std::string_view kAlwaysAsks[] = {
    "push", "publi", "releas", "lanca", "deploy", "upload", "sobe", "suba ", "subir", "github", "gitlab", "production", "producao", "prod ",
    "delet", "apag", "exclu", "remov", "eras", "wipe", "limp", "discard", "descart", "destr", "elimin", "reset", "revert", "drop", "trunc", "purge", "overwrit", "sobrescrev", "force ", "rm ",
    "pay", "paid", "paga", "pago", "pagu", "buy", "bought", "purchas", "compra", "compre ", "spend", "spent", "gast", "money", "dinheiro", "charge", "cobr", "credit", "invoice", "fatura", "boleto", "subscri", "assina",
    "approv", "aprov", "allow", "permi", "authori", "autoriz", "grant", "libera", "unlock",
};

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
        if (plain.starts_with(each) && plain.size() == each.size() + 1 && plain.back() >= '1' && plain.back() <= '9') return {Kind::Choose, plain.substr(each.size())};
    return {};
}

std::optional<std::string> DigitOf(std::string_view word) {
    const auto found = std::ranges::find(kNumbers, word, &std::pair<std::string_view, char>::first);
    return found == std::end(kNumbers) ? std::nullopt : std::optional(std::string(1, found->second));
}

SpokenWord HeardWordOf(std::string_view sentence) {
    const std::string plain = PlainWords(sentence);
    for (const std::string_view each : kAllow)
        if (plain.starts_with(each)) return {Kind::Allow, plain.substr(each.size())};
    const size_t last = plain.rfind(' ') + 1; // 0 when it is one word
    if (const std::optional<std::string> digit = DigitOf(std::string_view(plain).substr(last))) {
        if (const SpokenWord word = WordOf(plain.substr(0, last) + *digit); word.kind == Kind::Choose) return word;
    }
    return WordOf(sentence);
}

bool NeedsConfirm(std::string_view text, std::string_view more) {
    const std::string plain = " " + PlainWords(text) + " ";
    const auto has = [&](std::string_view beginning) { return plain.contains(" " + std::string(beginning)); };
    if (std::ranges::any_of(kAlwaysAsks, has)) return true;
    return std::ranges::any_of(std::views::split(more, ','), [&](const auto& each) {
        const std::string beginning = PlainWords(std::string_view(each));
        return !beginning.empty() && has(beginning);
    });
}

bool HasName(std::string_view text, std::string_view name) {
    const std::string plain = PlainWords(name);
    return !plain.empty() && (" " + PlainWords(text) + " ").contains(" " + plain + " ");
}

} // namespace next
