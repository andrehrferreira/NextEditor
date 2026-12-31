#include "code/syntax.h"
#include <algorithm>
#include <cctype>
#include <imgui.h>
#include <map>
#include <regex>

namespace next {
namespace {

/// `open` of a line whose comment goes on. The strings count from 1.
constexpr uint8_t kInComment = 255;
/// A longer line, such as one of a packed script, stays without colors. The same limit as in VS Code.
constexpr size_t kLongestLine = 20000;
constexpr size_t npos = std::string_view::npos;

bool IsDigit(char letter) { return std::isdigit(static_cast<unsigned char>(letter)); }
bool IsLetter(char letter) { return std::isalpha(static_cast<unsigned char>(letter)) || letter == '_' || static_cast<unsigned char>(letter) >= 0x80; }
bool IsWord(char letter) { return IsLetter(letter) || IsDigit(letter); }
bool IsSpace(char letter) { return letter == ' '; }
char Lower(char letter) { return static_cast<char>(std::tolower(static_cast<unsigned char>(letter))); }

/// Splits one line. Each grammar is a method, and all of them leave the parts in `tokens`, in order.
class Reader {
public:
    Reader(const Language& language, std::string_view line, LineState& state) : m_language(&language), m_line(line), m_state(state) {}

    std::vector<Token> Read() {
        switch (m_language->grammar) {
        case Grammar::Code: ReadCode(m_line.size()); break;
        case Grammar::Html: ReadHtml(); break;
        case Grammar::Css: ReadCss(m_line.size()); break;
        case Grammar::Markdown: ReadMarkdown(); break;
        }
        return std::move(m_tokens);
    }

private:
    bool StartsAt(std::string_view text) const { return !text.empty() && m_line.substr(m_at).starts_with(text); }
    char Next(size_t distance = 0) const { return m_at + distance < m_line.size() ? m_line[m_at + distance] : '\0'; }
    size_t FirstLetter(size_t from) const { return std::min(m_line.find_first_not_of(' ', from), m_line.size()); }

    /// Ends the part that begins at m_at. Parts of the same kind that touch become one.
    void Add(size_t to, TokenKind kind) {
        to = std::min(to, m_line.size());
        if (to <= m_at) return;
        if (!m_tokens.empty() && m_tokens.back().kind == kind && m_tokens.back().start + m_tokens.back().length == static_cast<int>(m_at)) m_tokens.back().length += static_cast<int>(to - m_at);
        else m_tokens.push_back({static_cast<int>(m_at), static_cast<int>(to - m_at), kind});
        m_at = to;
    }

    // ─── Strings and comments ────────────────────────────────────────────

    void ReadComment(size_t end, bool isOpen) {
        const std::string_view close = m_language->blockEnd;
        const size_t found = m_line.find(close, isOpen ? m_at : m_at + std::string_view(m_language->blockStart).size());
        const bool goesOn = found == npos || found >= end;
        m_state.open = goesOn ? kInComment : 0;
        Add(goesOn ? end : found + close.size(), TokenKind::Comment);
    }

    void ReadString(size_t end, size_t index, bool isOpen) {
        const TextSpan& span = m_language->strings[index];
        size_t to = m_at + (isOpen ? 0 : span.open.size());
        const size_t start = m_tokens.size();
        m_state.open = span.crossesLines ? static_cast<uint8_t>(index + 1) : 0;
        while (to < end) {
            if (span.hasEscapes && m_line[to] == '\\' && to + 1 < end) {
                Add(to, TokenKind::String);
                Add(to + 2, TokenKind::Escape);
                to = m_at;
            } else if (m_line.substr(to).starts_with(span.close)) {
                to += span.close.size();
                m_state.open = 0;
                break;
            } else {
                ++to;
            }
        }
        Add(std::min(to, end), TokenKind::String);
        const size_t after = FirstLetter(m_at);
        if (m_language->keyEnd != ':' || m_state.open || after >= end || m_line[after] != ':') return;
        for (size_t i = start; i < m_tokens.size(); ++i) m_tokens[i].kind = m_language->keys;
    }

    /// A comment or a string that begins here, or goes on from the line before.
    bool ReadSpan(size_t end) {
        if (m_state.open == kInComment && m_language->blockEnd) return ReadComment(end, true), true;
        if (m_state.open && m_state.open <= m_language->strings.size()) return ReadString(end, m_state.open - 1u, true), true;
        m_state.open = 0;
        if (m_language->blockStart && StartsAt(m_language->blockStart)) return ReadComment(end, false), true;
        if (m_language->lineComment && StartsAt(m_language->lineComment) && (!m_language->needsSpaceBeforeComment || m_at == 0 || IsSpace(m_line[m_at - 1]) || m_line[m_at - 1] == ';'))
            return Add(end, TokenKind::Comment), true;
        for (size_t i = 0; i < m_language->strings.size(); ++i)
            if (StartsAt(m_language->strings[i].open)) return ReadString(end, i, false), true;
        return false;
    }

    // ─── Code ────────────────────────────────────────────────────────────

    bool Has(const std::vector<std::string_view>& words, std::string_view word) const {
        if (!m_language->ignoresCase) return std::ranges::contains(words, word);
        return std::ranges::any_of(words, [&](std::string_view known) { return std::ranges::equal(known, word, {}, {}, Lower); });
    }

    TokenKind KindOf(std::string_view word, size_t end) const {
        if (Has(m_language->controls, word)) return TokenKind::Control;
        if (Has(m_language->keywords, word)) return TokenKind::Keyword;
        if (Has(m_language->constants, word)) return TokenKind::Constant;
        if (Has(m_language->types, word)) return TokenKind::Type;
        const char next = end < m_line.size() ? m_line[end] : '\0';
        constexpr size_t kLongestPrefix = 2;
        if (m_language->words == TokenKind::Variable && word.size() <= kLongestPrefix && (next == '"' || (next == '\'' && !m_language->hasLifetimes))) return TokenKind::Keyword; // f"", u8""
        if (m_language->hasCommands && next == '=') return TokenKind::Variable;
        if (m_language->words == TokenKind::String) return TokenKind::String;
        const size_t after = FirstLetter(end);
        if (after < m_line.size() && (m_line[after] == '(' || (next == '!' && m_line.substr(end + 1).starts_with('(')))) return TokenKind::Function;
        if (m_language->words != TokenKind::Variable) return m_language->words;
        const bool hasSmall = std::ranges::any_of(word, [](char letter) { return letter >= 'a' && letter <= 'z'; });
        if (!hasSmall && word.size() > 1 && std::isupper(static_cast<unsigned char>(word.front()))) return TokenKind::Fixed;
        return m_language->hasCapitalTypes && std::isupper(static_cast<unsigned char>(word.front())) ? TokenKind::Type : m_language->words;
    }

    size_t WordEnd(size_t from, size_t end) const {
        while (from < end && (IsWord(m_line[from]) || m_language->wordLetters.contains(m_line[from]))) ++from;
        return from;
    }

    void ReadNumber(size_t end) {
        const bool isHex = Next() == '0' && Lower(Next(1)) == 'x';
        size_t to = m_at;
        while (to < end) {
            const char letter = m_line[to], next = to + 1 < end ? m_line[to + 1] : '\0';
            const bool isExponent = !isHex && Lower(letter) == 'e' && (next == '-' || next == '+');
            const bool isDivider = letter == '\'' && std::isxdigit(static_cast<unsigned char>(next)) && to > m_at; // 1'000
            if (!IsWord(letter) && !isDivider && !(letter == '.' && next != '.')) break;
            to += isExponent ? 2 : 1;
        }
        Add(std::min(to, end), TokenKind::Number);
    }

    /// If a "/" here begins a regular expression and is no division.
    bool ExpectsValue() const {
        const size_t before = m_at ? m_line.find_last_not_of(' ', m_at - 1) : npos;
        if (before == npos || std::string_view("(,=:[!&|?{};>").contains(m_line[before])) return true;
        return !m_tokens.empty() && m_line.substr(0, before + 1).ends_with("return");
    }

    bool ReadPattern(size_t end) {
        if (!m_language->hasPatterns || Next() != '/' || !ExpectsValue()) return false;
        bool isInSet = false;
        for (size_t to = m_at + 1; to < end; ++to) {
            if (m_line[to] == '\\') ++to;
            else if (m_line[to] == '[') isInSet = true;
            else if (m_line[to] == ']') isInSet = false;
            else if (m_line[to] == '/' && !isInSet) return Add(WordEnd(to + 1, end), TokenKind::String), true;
        }
        return false;
    }

    /// 'a and 'a' in Rust.
    bool ReadLifetime(size_t end) {
        if (!m_language->hasLifetimes || Next() != '\'') return false;
        if (Next(1) == '\\') return Add(std::min(m_line.find('\'', m_at + 3), end - 1) + 1, TokenKind::String), true;
        size_t letter = m_at + 1;
        do ++letter;
        while (letter < end && (static_cast<unsigned char>(m_line[letter]) & 0xC0) == 0x80);
        if (letter < end && m_line[letter] == '\'') return Add(letter + 1, TokenKind::String), true;
        return Add(std::max(WordEnd(m_at + 1, end), m_at + 1), TokenKind::Type), true;
    }

    bool ReadMarked(size_t end) {
        const bool isVariable = m_language->variableMarks.contains(Next()), isFunction = m_language->functionMarks.contains(Next());
        if ((!isVariable && !isFunction) || m_at + 1 >= end) return false;
        size_t to = m_at + 1;
        if (isVariable && m_line[to] == '{') to = std::min(m_line.find('}', to), end - 1) + 1;
        else if (isVariable && std::string_view("?#!*@$").contains(m_line[to])) ++to;
        else while (to < end && IsWord(m_line[to])) ++to;
        if (to == m_at + 1) return false;
        Add(to, isVariable ? TokenKind::Variable : TokenKind::Function);
        return true;
    }

    /// "#include <a>", up to the end of its first word and the name of the file.
    bool ReadDirective(size_t end) {
        if (!m_language->directive || Next() != m_language->directive || FirstLetter(0) != m_at) return false;
        const size_t word = FirstLetter(m_at + 1), to = WordEnd(word, end);
        const bool hasFile = m_line.substr(word, to - word) == "include";
        Add(to, TokenKind::Directive);
        const size_t file = FirstLetter(to);
        if (!hasFile || file >= end || m_line[file] != '<') return true;
        Add(file, TokenKind::Text);
        Add(end, TokenKind::String);
        return true;
    }

    /// The name before "=" or ":", for the languages that have one in each line.
    void ReadKey(size_t end) {
        if (!m_language->keyEnd || (m_language->keyEnd == ':' && m_language->words == TokenKind::Text)) return; // the keys of JSON are strings
        size_t from = FirstLetter(m_at);
        while (m_language->keyEnd == ':' && m_line.substr(from).starts_with("- ")) from = FirstLetter(from + 1);
        if (from >= end || std::string_view("#\"'").contains(m_line[from])) return;
        if (m_language->keyEnd == '=' && m_line[from] == '[') return Add(from, TokenKind::Text), Add(std::min(m_line.rfind(']'), end - 1) + 1, TokenKind::Type);
        for (size_t to = from; to < end; ++to) {
            if (m_language->keyEnd == ':' && m_line[to] == '#' && m_line[to - 1] == ' ') return;
            if (m_line[to] != m_language->keyEnd || (m_language->keyEnd == ':' && to + 1 < end && m_line[to + 1] != ' ')) continue;
            Add(from, TokenKind::Text);
            return Add(to, m_language->keys);
        }
    }

    void ReadCode(size_t end) {
        if (m_at == 0 && !m_state.open) ReadKey(end);
        bool isCommand = m_language->hasCommands && !m_state.open;
        while (m_at < end) {
            const char letter = Next();
            const bool isAfterSpace = m_at == 0 || IsSpace(m_line[m_at - 1]);
            if (ReadSpan(end) || ReadDirective(end) || ReadPattern(end) || ReadLifetime(end) || ReadMarked(end)) {
                isCommand = false;
            } else if (IsDigit(letter)) {
                ReadNumber(end);
                isCommand = false;
            } else if (m_language->hasCommands && letter == '-' && isAfterSpace && (IsLetter(Next(1)) || Next(1) == '-')) {
                Add(WordEnd(m_at + 1, end), TokenKind::Constant);
            } else if (IsLetter(letter) || (isCommand && std::string_view("./~").contains(letter))) {
                const size_t to = std::max(WordEnd(m_at, end), m_at + 1);
                const TokenKind kind = KindOf(m_line.substr(m_at, to - m_at), to);
                const bool isName = isCommand && kind == TokenKind::Text;
                Add(to, isName ? TokenKind::Function : kind);
                if (isCommand) isCommand = kind == TokenKind::Control; // after "then" comes a command
            } else {
                if (m_language->hasCommands && !IsSpace(letter)) isCommand = std::string_view("|&;({").contains(letter);
                Add(m_at + 1, TokenKind::Text);
            }
        }
    }

    // ─── CSS ─────────────────────────────────────────────────────────────

    /// Words, numbers and colors after the ":" of a property.
    void ReadCssValue(size_t end) {
        while (m_at < end) {
            const char letter = Next();
            if (ReadSpan(end)) continue;
            if (IsDigit(letter)) ReadNumber(end);
            else if (letter == '#') Add(WordEnd(m_at + 1, end), TokenKind::String);
            else if (letter == '!') Add(WordEnd(m_at + 1, end), TokenKind::Keyword);
            else if (IsLetter(letter) || (letter == '-' && Next(1) == '-')) {
                const size_t to = WordEnd(m_at, end);
                Add(to, to < end && m_line[to] == '(' ? TokenKind::Function : letter == '-' ? TokenKind::Attribute : TokenKind::String);
            } else Add(m_at + 1, TokenKind::Text);
        }
    }

    /// Each part up to "{", "}" or ";" is a selector, a property with its value, or a rule that begins with "@".
    void ReadCss(size_t end) {
        while (m_at < end) {
            if ((m_state.open || StartsAt("/*")) && ReadSpan(end)) continue;
            const size_t start = FirstLetter(m_at);
            Add(std::min(start, end), TokenKind::Text);
            if (m_at >= end) return;
            const size_t stop = std::min(m_line.find_first_of("{};", m_at), end), note = std::min(m_line.find("/*", m_at), end), part = std::min(stop, note);
            const char last = stop < end ? m_line[stop] : '\0';
            const size_t colon = m_line.find(':', m_at);
            if (m_state.isInside) {
                ReadCssValue(part);
            } else if (Next() == '@') {
                Add(WordEnd(m_at + 1, part), TokenKind::Control);
                ReadCssValue(part);
            } else if (last != '{' && colon < part && (last || colon + 1 >= part || m_line[colon + 1] == ' ')) {
                Add(colon, TokenKind::Attribute);
                Add(colon + 1, TokenKind::Text);
                m_state.isInside = true;
                ReadCssValue(part);
            } else {
                Add(part, TokenKind::Escape);
            }
            if (note < stop) continue;
            if (last) m_state.isInside = false;
            Add(std::min(stop + 1, end), TokenKind::Text);
        }
    }

    // ─── HTML ────────────────────────────────────────────────────────────

    /// The part of the line that is in another language.
    void ReadInner(size_t end) {
        const Language* own = std::exchange(m_language, &Languages()[m_state.inner - 1u]);
        if (m_language->grammar == Grammar::Css) ReadCss(end);
        else if (m_language->grammar == Grammar::Code) ReadCode(end);
        else Add(end, TokenKind::Text);
        m_language = own;
    }

    static uint8_t InnerOf(std::string_view file) { return static_cast<uint8_t>(&LanguageOf(file) - Languages().data() + 1); }

    void ReadHtmlTag() {
        const size_t name = m_at + (Next(1) == '/' ? 2 : 1);
        size_t to = name;
        while (to < m_line.size() && (IsWord(m_line[to]) || m_line[to] == '-' || m_line[to] == ':' || m_line[to] == '!')) ++to;
        Add(name, TokenKind::Text);
        const std::string_view tag = m_line.substr(name, to - name);
        if (m_line[name - 1] != '/') m_state.inner = tag == "script" ? InnerOf("a.js") : tag == "style" ? InnerOf("a.css") : 0;
        Add(to, TokenKind::Tag);
        m_state.isInside = true;
    }

    void ReadHtml() {
        while (m_at < m_line.size()) {
            if (m_state.inner && !m_state.isInside) {
                const size_t end = std::min(m_line.find(m_state.inner == InnerOf("a.js") ? "</script" : "</style", m_at), m_line.size());
                ReadInner(end);
                if (end == m_line.size()) return;
                m_state = {};
            }
            if (m_state.open || (!m_state.isInside && StartsAt(m_language->blockStart))) {
                ReadSpan(m_line.size());
            } else if (m_state.isInside) {
                if (Next() == '"' || Next() == '\'') ReadSpan(m_line.size());
                else if (Next() == '>') m_state.isInside = false, Add(m_at + 1, TokenKind::Text);
                else if (IsWord(Next())) Add(std::min(m_line.find_first_of(" =/>\"'", m_at), m_line.size()), TokenKind::Attribute);
                else Add(m_at + 1, TokenKind::Text);
            } else if (Next() == '<' && (IsLetter(Next(1)) || Next(1) == '/' || Next(1) == '!')) {
                ReadHtmlTag();
            } else if (const size_t to = m_line.find(';', m_at); Next() == '&' && to != npos && to - m_at < 12 && m_line.find(' ', m_at) > to) {
                Add(to + 1, TokenKind::Keyword);
            } else {
                Add(m_at + 1, TokenKind::Text);
            }
        }
    }

    // ─── Markdown ────────────────────────────────────────────────────────

    /// The language after ``` by its name or the ending of its files.
    static uint8_t FenceOf(std::string_view name) {
        constexpr std::pair<std::string_view, std::string_view> kNames[] = {{"python", "a.py"}, {"typescript", "a.ts"}, {"javascript", "a.js"}, {"rust", "a.rs"}, {"shell", "a.sh"}, {"console", "a.sh"}, {"powershell", "a.ps1"},
                                                                            {"pwsh", "a.ps1"},  {"csharp", "a.cs"},     {"c++", "a.cpp"}};
        name = name.substr(0, name.find_first_of(" {"));
        const auto known = std::ranges::find(kNames, name, &std::pair<std::string_view, std::string_view>::first);
        return InnerOf(known == std::end(kNames) ? "a." + std::string(name) : std::string(known->second));
    }

    void ReadMarkdown() {
        const size_t text = FirstLetter(0);
        const std::string_view line = m_line.substr(text);
        const bool isFence = line.starts_with("```") || line.starts_with("~~~");
        if (m_state.inner) {
            if (!isFence) return ReadInner(m_line.size());
            m_state = {};
            return Add(m_line.size(), TokenKind::Text);
        }
        if (!m_state.open) {
            if (isFence) {
                m_state.inner = FenceOf(line.substr(std::min(line.find_first_not_of(line[0]), line.size())));
                return Add(m_line.size(), TokenKind::Text);
            }
            const size_t marks = std::min(line.find_first_not_of('#'), line.size());
            if (marks && marks <= 6 && (marks == line.size() || line[marks] == ' ')) return Add(m_line.size(), TokenKind::Fixed);
            const size_t digits = std::min(line.find_first_not_of("0123456789"), line.size());
            const bool isNumbered = digits && (line.substr(digits).starts_with(". ") || line.substr(digits).starts_with(") "));
            if (line.starts_with("- ") || line.starts_with("* ") || line.starts_with("+ ") || isNumbered) Add(text, TokenKind::Text), Add(text + digits + 1, TokenKind::Mark);
            else if (line.starts_with(">")) Add(text, TokenKind::Text), Add(text + 1, TokenKind::Tag);
        }
        while (m_at < m_line.size()) {
            if (m_state.open || StartsAt(m_language->blockStart)) {
                ReadComment(m_line.size(), m_state.open != 0);
            } else if (Next() == '`') {
                const size_t ticks = std::min(m_line.find_first_not_of('`', m_at), m_line.size()) - m_at, end = m_line.find(m_line.substr(m_at, ticks), m_at + ticks);
                Add(end == npos ? m_at + ticks : end + ticks, end == npos ? TokenKind::Text : TokenKind::Fixed);
            } else if (const size_t end = m_line.find("](", m_at); Next() == '[' && end != npos && m_line.find('[', m_at + 1) > end) {
                Add(m_at + 1, TokenKind::Text);
                Add(end, TokenKind::String);
            } else {
                Add(m_at + 1, TokenKind::Text);
            }
        }
    }

    const Language* m_language;
    std::string_view m_line;
    LineState& m_state;
    size_t m_at = 0;
    std::vector<Token> m_tokens;
};

} // namespace

uint32_t ColorOf(TokenKind kind) {
    switch (kind) {
    case TokenKind::Text: break;
    case TokenKind::Keyword: return IM_COL32(255, 123, 114, 255);
    case TokenKind::Constant: return IM_COL32(86, 156, 214, 255);
    case TokenKind::Function: return IM_COL32(210, 168, 255, 255);
    case TokenKind::Number: return IM_COL32(181, 206, 168, 255);
    case TokenKind::String: return IM_COL32(165, 214, 255, 255);
    case TokenKind::Comment: return IM_COL32(139, 148, 158, 255);
    case TokenKind::Directive:
    case TokenKind::Control: return IM_COL32(197, 134, 192, 255);
    case TokenKind::Type: return IM_COL32(78, 201, 176, 255);
    case TokenKind::Variable: return IM_COL32(201, 209, 217, 255);
    case TokenKind::Attribute: return IM_COL32(156, 220, 254, 255);
    case TokenKind::Tag: return IM_COL32(126, 231, 135, 255);
    case TokenKind::Escape: return IM_COL32(215, 186, 125, 255);
    case TokenKind::Fixed: return IM_COL32(121, 192, 255, 255);
    case TokenKind::Mark: return IM_COL32(255, 166, 87, 255);
    }
    return IM_COL32(187, 190, 191, 255);
}

std::vector<Token> TokenizeLine(const Language& language, std::string_view line, LineState& state) {
    if (line.size() > kLongestLine) return {{0, static_cast<int>(line.size()), TokenKind::Text}};
    return Reader(language, line, state).Read();
}

std::string_view ClosingOf(const Language& language, std::string_view line, size_t column, LineState state, char typed) {
    constexpr std::string_view kOpen = "([{", kClose = ")]}", kBefore = " ;:.,=}])>"; // as in VS Code
    if (column < line.size() && !kBefore.contains(line[column])) return {};
    if (const size_t bracket = kOpen.find(typed); bracket != std::string_view::npos) return kClose.substr(bracket, 1);
    std::string before(line.substr(0, column));
    LineState after = state;
    if (const TokenKind kind = TokenizeLine(language, before + " ", after).back().kind; kind == TokenKind::String || kind == TokenKind::Comment || before.ends_with('\\')) return {};
    const Language& spoken = after.inner && !after.isInside ? Languages()[after.inner - 1u] : language;
    const std::string one(1, typed), three(3, typed);
    const auto closing = [&](std::string_view open) {
        const auto span = std::ranges::find_if(spoken.strings, [&](const TextSpan& each) { return each.open == open && each.close == open; });
        return span == spoken.strings.end() ? std::string_view() : span->close;
    };
    if (spoken.grammar == Grammar::Markdown || closing(one).empty()) return {};
    if (before.ends_with(typed)) return before.ends_with(three.substr(1)) && !before.ends_with(three) ? closing(three) : std::string_view();
    if (before.empty() || !IsWord(before.back())) return closing(one);
    const std::vector<Token> tokens = TokenizeLine(language, before + typed, state); // f"" has a word before it, and don't has one too
    return tokens.size() > 1 && tokens[tokens.size() - 2].kind == TokenKind::Keyword && tokens.back().kind == TokenKind::String ? closing(one) : std::string_view();
}

std::vector<std::vector<Token>> Tokenize(const Language& language, const std::vector<std::string>& lines) {
    std::vector<std::vector<Token>> result;
    LineState state;
    for (const std::string& line : lines) result.push_back(TokenizeLine(language, line, state));
    return result;
}

std::vector<Symbol> FindSymbols(const Language& language, const std::vector<std::string>& lines) {
    std::vector<Symbol> symbols;
    if (!language.symbols) return symbols;
    static std::map<const char*, std::regex> patterns;
    const std::regex& pattern = patterns.try_emplace(language.symbols, language.symbols).first->second;
    constexpr size_t kLongest = 200, kMostLines = 20000; // a longer file is data, and would take seconds
    for (size_t i = 0; i < std::min(lines.size(), kMostLines); ++i) {
        std::smatch match;
        if (lines[i].size() > kLongest || !std::regex_search(lines[i], match, pattern, std::regex_constants::match_continuous)) continue;
        std::string text = match[2].matched ? match[2].str() : match[3].str();
        while (!text.empty() && text.back() == ' ') text.pop_back();
        symbols.push_back({std::move(text), static_cast<int>(i), static_cast<int>(match[1].length()) / 4});
    }
    return symbols;
}

} // namespace next
