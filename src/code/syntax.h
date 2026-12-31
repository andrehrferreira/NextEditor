#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace next {

enum class TokenKind {
    Text,
    /// Words of the language that declare something: "class", "int".
    Keyword,
    /// Words of the language with a value or that modify another: "true", "const".
    Constant,
    Function,
    Number,
    String,
    Comment,
    Directive,
    /// Words that change what runs next: "if", "return".
    Control,
    Type,
    Variable,
    /// Name of a value: an attribute of HTML, a property of CSS, a key of TOML.
    Attribute,
    /// Name of a tag, or a key of JSON and YAML.
    Tag,
    /// "\n" inside of a string, and a selector of CSS.
    Escape,
    /// A name that never changes, such as MAX_SIZE, and a title of Markdown.
    Fixed,
    /// The mark of a list of Markdown.
    Mark,
};

/// Color of each kind in the theme "Dark 2026" of VS Code, as an ImU32.
uint32_t ColorOf(TokenKind kind);

struct Token {
    bool operator==(const Token&) const = default;

    int start = 0;
    int length = 0;
    TokenKind kind = TokenKind::Text;
};

/// Text between two marks.
struct TextSpan {
    std::string_view open;
    std::string_view close;
    /// "\" takes the next letter with it.
    bool hasEscapes = true;
    /// It can go on in the next line.
    bool crossesLines = false;
};

enum class Grammar { Code, Html, Css, Markdown };

/// A language is a table. What is not in it has the usual value.
struct Language {
    const char* name = "";
    /// Endings of the names of its files.
    std::vector<std::string_view> extensions = {};
    std::vector<std::string_view> keywords = {};
    std::vector<std::string_view> constants = {};
    /// Names that completion offers.
    std::vector<std::string_view> library = {};
    const char* lineComment = nullptr;
    const char* blockStart = nullptr;
    const char* blockEnd = nullptr;
    /// Begins the lines for the preprocessor.
    char directive = 0;

    Grammar grammar = Grammar::Code;
    std::vector<std::string_view> controls = {};
    std::vector<std::string_view> types = {};
    /// The first one that fits wins, so the longer ones come first.
    std::vector<TextSpan> strings = {{"\"", "\""}, {"'", "'"}};
    /// Of the words that are in no list.
    TokenKind words = TokenKind::Variable;
    /// What a word can have besides letters, numbers and "_".
    std::string_view wordLetters = "";
    /// Letters that begin a variable, such as "$", or a function, such as "@".
    std::string_view variableMarks = "";
    std::string_view functionMarks = "";
    /// Makes a key of the string before it, or of what is before it in the line. 0 for none.
    char keyEnd = 0;
    TokenKind keys = TokenKind::Tag;
    /// A word that begins with a capital letter is a type.
    bool hasCapitalTypes = false;
    bool ignoresCase = false;
    /// "x#y" has no comment, only "x #y" does.
    bool needsSpaceBeforeComment = false;
    /// 'a is a name, and only 'a' is a letter.
    bool hasLifetimes = false;
    /// Text between "/" where a value is expected.
    bool hasPatterns = false;
    /// The first word of each part of a line is a command, as in a shell.
    bool hasCommands = false;
    /// Its blocks are what stands further to the right, and not what is between two brackets.
    bool foldsByIndent = false;
    /// Finds functions and types: 1 is what is before the name, 2 or 3 is the name.
    const char* symbols = nullptr;
};

/// What goes on from one line to the next.
struct LineState {
    /// The string or comment that is still open, 0 for none.
    uint8_t open = 0;
    /// Inside of a tag of HTML, or of a value of CSS.
    bool isInside = false;
    /// Language inside of this one, 0 for none: a script of HTML, a block of code of Markdown.
    uint8_t inner = 0;
};

/// Every language, the plain text at the end.
const std::vector<Language>& Languages();
/// Language of a file by its name. Unknown files are plain text.
const Language& LanguageOf(std::string_view file);

/// Splits one line. `state` is the one after the line before, and becomes the one after this line.
std::vector<Token> TokenizeLine(const Language& language, std::string_view line, LineState& state);
/// What the editor puts after a bracket or quote that is typed at `column`, empty for nothing. `state` is the one before the line.
std::string_view ClosingOf(const Language& language, std::string_view line, size_t column, LineState state, char typed);
std::vector<std::vector<Token>> Tokenize(const Language& language, const std::vector<std::string>& lines);

/// A function or a type.
struct Symbol {
    std::string name;
    int line = 0;
    int depth = 0;
};
std::vector<Symbol> FindSymbols(const Language& language, const std::vector<std::string>& lines);

} // namespace next
