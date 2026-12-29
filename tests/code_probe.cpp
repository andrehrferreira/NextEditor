// Runs the part of src/code that needs no window, for test_code.py. Answers with one JSON.
//   code_probe colors NAME   the kinds of the words of the text at the input, by the name of its file: [[["int", 1], ...], ...]
//   code_probe save          what is written to the disk after "// new" is typed at the start of the text
//   code_probe symbols NAME  the names of its functions and types
//   code_probe edit          the text and the first line that changed, after each of some changes and their undo
#include "code/syntax.h"
#include "code/text_buffer.h"
#include "platform/crash_report.h"
#include "platform/json_text.h"
#include "settings/settings.h"
#include <cstdio>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace next;

void next::WriteLog(std::string_view, std::string_view, std::string_view) {}

int main(int count, char** given) {
    const std::string what = count > 1 ? given[1] : "", name = count > 2 ? given[2] : "";
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    const std::string text{std::istreambuf_iterator<char>(std::cin), {}};
    SettingSection section{"Code", {}};
    Setting indent;
    indent.id = "code.indent", indent.type = SettingType::Number, indent.standard = 4.0, indent.minimum = 1, indent.maximum = 8;
    section.settings.push_back(indent);
    GetSettings().Declare(section);
    GetSettings().Open({}, {});

    Json answer = Json::array();
    TextBuffer buffer(text);
    const Language& language = LanguageOf(name);
    if (what == "colors") {
        const std::vector<std::vector<Token>> tokens = Tokenize(language, buffer.Lines());
        for (size_t i = 0; i < tokens.size(); ++i) {
            Json line = Json::array();
            for (const Token& token : tokens[i]) line.push_back({buffer.Lines()[i].substr(static_cast<size_t>(token.start), static_cast<size_t>(token.length)), static_cast<int>(token.kind)});
            answer.push_back(line);
        }
    } else if (what == "symbols") {
        for (const Symbol& symbol : FindSymbols(language, buffer.Lines())) answer.push_back(symbol.name);
    } else if (what == "save") {
        buffer.Type("// new\n");
        answer = WithTabsOf(buffer.Text(), text, IndentSize());
    } else if (what == "edit") {
        const auto note = [&] { answer.push_back({buffer.Text(), buffer.TakeFirstChanged()}); };
        note();
        buffer.MoveTo({1, 0}, false);
        buffer.Type("x"), buffer.Type("y");
        note();
        buffer.Undo();
        note();
        buffer.Redo();
        note();
        buffer.DuplicateLines();
        note();
    }
    std::fputs(answer.dump(-1, ' ', false, Json::error_handler_t::replace).c_str(), stdout);
}
