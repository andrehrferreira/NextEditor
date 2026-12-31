// Runs the part of src/code that needs no window, for test_code.py. Answers with one JSON.
//   code_probe colors NAME   the kinds of the words of the text at the input, by the name of its file: [[["int", 1], ...], ...]
//   code_probe save          what is written to the disk after "// new" is typed at the start of the text
//   code_probe tabs          the columns where the tabs of each line begin, and then the ones of a new line with 9 spaces
//   code_probe symbols NAME  the names of its functions and types
//   code_probe closing NAME  what is put after each typed sign of {"at": [["text before the cursor", "text after it", "sign"], ...]}
//   code_probe guides        how many guides each line has, then the one of each line: [step, first line, last line]
//   code_probe folds FILE     {"text": "...", "steps": [["close", line], ["open", line], ["close-all"], ["open-all"], ["show", line], ["around", line], ["leads", rows above the screen, most], ["wrap", columns], ["unwrap"], ["replace", [line, column], [line, column], "text"]]}, and "type" to change it before anybody looks again
//                             what can be closed at first, [[first line, last line], ...], then after each step the lines that are left to see, with wrap [[line, letters of a row], ...], or for "around" the smallest open and closed one, and for "leads" [[line, row], ...]
//   code_probe pace           milliseconds: the guide of the cursor, the folds, and their rows, in a block of 120 thousand lines
//   code_probe edit          the text and the first line that changed, after each of some changes and their undo
//   code_probe run           what is there after each step of {"text": "...", "steps": [["join"], ...]}: the text, the selection, the matches, ...
//   code_probe rounds        in how many of many random rounds the matches after a change are not the ones of a new search
#include "code/blocks.h"
#include "code/syntax.h"
#include "code/text_buffer.h"
#include "code/text_find.h"
#include "platform/crash_report.h"
#include "platform/json_text.h"
#include "settings/settings.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

using namespace next;

void next::WriteLog(std::string_view, std::string_view, std::string_view) {}

namespace {

/// Goes on as the frames of the editor do, until the matches are known.
void Settle(TextBuffer& buffer, TextFind& find) {
    do {
        find.Follow(buffer.TakeChanged());
        std::this_thread::sleep_for(std::chrono::milliseconds(find.IsWorking()));
    } while (find.IsWorking());
}

/// The rows of wrapped lines, each as [line, its letters], or null when a place does not lead to its row and back.
Json PartsOf(const Folds& folds, const std::vector<std::string>& lines) {
    Json parts = Json::array();
    for (int row = 0; row < folds.Rows(); ++row) {
        const int line = folds.LineAt(row), part = row - folds.RowOf(line), start = folds.StartOf(line, part);
        if (part >= folds.RowsOf(line) || folds.PartOf({line, start}) != part) return {};
        const std::string& text = lines[static_cast<size_t>(line)];
        const size_t end = part + 1 < folds.RowsOf(line) ? static_cast<size_t>(folds.StartOf(line, part + 1)) : text.size();
        parts.push_back({line, text.substr(static_cast<size_t>(start), end - static_cast<size_t>(start))});
    }
    return parts;
}

/// Two for an emoji, as on the screen, and none for what joins two of them.
int ColumnsOf(std::string_view text, size_t at) { return text.substr(at).starts_with("\xE2\x80\x8D") ? 0 : static_cast<unsigned char>(text[at]) < 0xF0 ? 1 : 2; }

/// The lines that are left to see, or null when the rows do not lead to the same ones.
Json RowsOf(const Folds& folds, int count) {
    Json seen = Json::array(), rows = Json::array();
    bool fits = true;
    for (int line = 0; line < count; ++line) {
        if (!folds.Hides(line)) seen.push_back(line);
        fits &= folds.RowOf(line) == static_cast<int>(seen.size()) - 1;
    }
    for (int row = 0; row < folds.Rows(); ++row) rows.push_back(folds.LineAt(row));
    return fits && rows == seen ? seen : Json();
}

Json PlaceOf(Position from, Position to) { return {from.line, from.column, to.line, to.column}; }

void Do(TextBuffer& buffer, TextFind& find, const Json& step) {
    const std::string what = step[0];
    if (what == "select") buffer.MoveTo({step[1], step[2]}, false), buffer.MoveTo({step[3], step[4]}, true);
    else if (what == "type") buffer.Type(step[1].get<std::string>());
    else if (what == "pair") buffer.TypePair(step[1].get<std::string>().front(), step[2].get<std::string>());
    else if (what == "over") buffer.TypeOver(step[1].get<std::string>().front());
    else if (what == "around") buffer.Surround(step[1].get<std::string>().front(), step[2].get<std::string>().front());
    else if (what == "copy") buffer.CopyLines(step[1]);
    else if (what == "move") buffer.MoveLines(step[1]);
    else if (what == "join") buffer.JoinLines();
    else if (what == "sort") buffer.SortLines(step[1]);
    else if (what == "comment") buffer.ToggleComment("//");
    else if (what == "indent") buffer.Indent(step[1]);
    else if (what == "undo") buffer.Undo();
    else if (what == "replace many") {
        std::vector<TextChange> changes;
        for (const Json& each : step[1]) changes.push_back({{each[0], each[1]}, {each[2], each[3]}, each[4]});
        buffer.ReplaceMany(std::move(changes), "Many");
    }
    else if (what == "go by") buffer.Move(static_cast<Movement>(step[1].get<int>()), step[2], 2);
    else if (what == "all") buffer.SelectAll();
    else if (what == "word") buffer.SelectWordAt({step[1], step[2]});
    else if (what == "line") buffer.SelectLineAt(step[1]);
    else if (what == "bracket") {
        if (const auto pair = buffer.BracketsAt(buffer.cursor, step.size() > 1 ? step[1].get<int>() : 1000)) buffer.MoveTo(pair->to, false);
    }
    else if (what == "new line") buffer.NewLine();
    else if (what == "erase") buffer.Erase(step[1], step[2]);
    else if (what == "redo") buffer.Redo();
    else if (what == "carets") {
        std::vector<Caret> carets;
        for (size_t i = 1; i < step.size(); ++i) carets.push_back({{step[i][2], step[i][3]}, {step[i][0], step[i][1]}});
        buffer.SetCarets(carets);
    }
    else if (what == "toggle") buffer.ToggleCaret({step[1], step[2]});
    else if (what == "select next") buffer.SelectNext(step.size() > 1);
    else if (what == "select same") buffer.SelectAllSame(step.size() > 1);
    else if (what == "cut") buffer.Cut();
    else if (what == "paste") buffer.Paste(step[1].get<std::string>());
    else if (what == "find") find.Ask({step[1], step[2], step[3], step[4]});
    else if (what == "in selection") find.KeepInSelection(step[1]);
    else if (what == "replace") find.Replace(step[1]);
    else if (what == "replace all") find.ReplaceAll(step[1]);
    else if (const TextFind::Match* match = what == "go" ? find.Beside(step[1]) : nullptr) buffer.MoveTo(match->at, false), buffer.MoveTo(match->End(), true);
}

Json Run(const Json& asked) {
    Json answer = Json::array();
    TextBuffer buffer(asked["text"].get<std::string>());
    TextFind find(buffer);
    for (const Json& step : asked["steps"]) {
        Settle(buffer, find);
        Do(buffer, find, step);
        Settle(buffer, find);
        Json matches = Json::array();
        for (const TextFind::Match& match : find.Matches()) matches.push_back(PlaceOf(match.at, match.End()));
        Json carets = Json::array();
        for (const Caret& caret : buffer.Carets()) carets.push_back(PlaceOf(caret.anchor, caret.cursor));
        answer.push_back({{"text", buffer.Text()}, {"carets", carets}, {"copied", buffer.CopiedText()}, {"selection", PlaceOf(buffer.anchor, buffer.cursor)}, {"matches", matches}, {"selected", find.Selected()}, {"problem", find.Problem()}});
    }
    return answer;
}

/// Does random changes, some of them while a search goes on, and compares the matches with the ones of a search from the start.
int DifferentRounds(int rounds) {
    std::mt19937 dice(7);
    const auto roll = [&](int sides) { return static_cast<int>(dice() % static_cast<unsigned>(sides)); };
    int different = 0;
    for (int round = 0; round < rounds; ++round) {
        std::string text;
        for (int line = roll(12); line >= 0; --line) text += std::string(static_cast<size_t>(roll(4)), 'a') + (roll(2) ? "b" : "") + (line ? "\n" : "");
        const TextQuery query = round % 2 ? TextQuery{"a+", false, false, true} : TextQuery{"ab", false, false, false};
        const std::vector<Json> steps{{"type", "ab\nab"}, {"type", "a"}, {"move", 1}, {"copy", -1}, {"copy", 1}, {"join"}, {"sort", false}, {"sort", true}, {"undo"}, {"redo"}, {"in selection", true}, {"in selection", false}};
        TextBuffer buffer(text);
        TextFind find(buffer);
        find.Ask(query);
        for (int step = 0; step < 12; ++step) {
            Do(buffer, find, {"select", roll(12), roll(4), roll(12), roll(4)});
            Do(buffer, find, steps[static_cast<size_t>(roll(static_cast<int>(steps.size())))]);
            if (roll(4)) Settle(buffer, find);
        }
        Settle(buffer, find);
        const auto isSame = [&] {
            TextBuffer other(buffer.Text());
            other.part = buffer.part;
            TextFind whole(other);
            whole.Ask(query);
            Settle(other, whole);
            return std::ranges::equal(find.Matches(), whole.Matches(), [](const auto& a, const auto& b) { return a.at == b.at && a.size == b.size; });
        };
        bool isRight = isSame();
        const std::string before = buffer.Text();
        const size_t count = find.Matches().size();
        find.ReplaceAll("X");
        Settle(buffer, find);
        isRight &= isSame() && find.Matches().empty() && static_cast<size_t>(std::ranges::count(buffer.Text(), 'X')) == count;
        if (count) buffer.Undo();
        Settle(buffer, find);
        isRight &= isSame() && buffer.Text() == before;
        while (buffer.UndoLabel()) buffer.Undo();
        if (!isRight || buffer.Text() != text) ++different;
    }
    return different;
}

} // namespace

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
    } else if (what == "closing") {
        for (const Json& at : Json::parse(text)["at"]) {
            const TextBuffer whole(at[0].get<std::string>() + at[1].get<std::string>()), before(at[0].get<std::string>());
            const size_t last = before.Lines().size() - 1;
            LineState state;
            for (size_t i = 0; i < last; ++i) TokenizeLine(language, before.Lines()[i], state);
            answer.push_back(ClosingOf(language, whole.Lines()[last], before.Lines()[last].size(), state, at[2].get<std::string>().front()));
        }
    } else if (what == "guides") {
        for (int line = 0; line < static_cast<int>(buffer.Lines().size()); ++line) {
            const Guide guide = GuideAround(buffer.Lines(), line, 4);
            answer.push_back({GuidesOf(buffer.Lines(), line, 4), {guide.step, guide.first, guide.last}});
        }
    } else if (what == "folds") {
        const Json asked = Json::parse(text);
        TextBuffer changing(asked["text"].get<std::string>());
        Folds folds;
        const auto look = [&] {
            folds.Follow(changing.TakeChanged(), static_cast<int>(changing.Lines().size()));
            folds.Take(FindFolds(language, changing.Lines()));
        };
        look();
        answer.push_back(Json::array());
        for (const Fold& fold : FindFolds(language, changing.Lines())) answer.back().push_back({fold.first, fold.last});
        for (const Json& step : asked["steps"]) {
            const std::string does = step[0];
            if (does == "around") {
                const auto lines = [](const Fold* fold) { return fold ? Json{fold->first, fold->last} : Json(); };
                answer.push_back({lines(folds.Around(step[1], false)), lines(folds.Around(step[1], true))});
                continue;
            }
            if (does == "leads") {
                answer.push_back(Json::array());
                for (const Folds::Lead& lead : folds.Leads(step[1], step[2])) answer.back().push_back({lead.line, lead.row});
                continue;
            }
            if (does == "close" || does == "open") folds.Set(step[1], does == "close");
            if (does == "close-all" || does == "open-all") folds.SetAll(does == "close-all");
            if (does == "show") folds.Show(step[1]);
            if (does == "wrap") folds.Wrap([&, columns = step[1].get<int>()](int line) { return BreaksOf(changing.Lines()[static_cast<size_t>(line)], columns, ColumnsOf); });
            if (does == "unwrap") folds.Wrap(nullptr);
            if (does == "type") changing.Replace({step[1][0], step[1][1]}, {step[2][0], step[2][1]}, step[3].get<std::string>(), "Change"), folds.Follow(changing.TakeChanged(), static_cast<int>(changing.Lines().size()));
            if (does == "replace") changing.Replace({step[1][0], step[1][1]}, {step[2][0], step[2][1]}, step[3].get<std::string>(), "Change"), look();
            answer.push_back(folds.IsWrapped() ? PartsOf(folds, changing.Lines()) : RowsOf(folds, static_cast<int>(changing.Lines().size())));
        }
    } else if (what == "pace") {
        std::string code = "void F() {\n";
        for (int i = 0; i < 20000; ++i) code += "    if (a) {\n        SomeLongerName(\"{\", another);\n\n        c[0] = 1; // {\n    }\n    SomeOtherName(another);\n";
        const TextBuffer large(code + "}\n");
        const auto measure = [&](const auto& work) {
            const auto start = std::chrono::steady_clock::now();
            work();
            answer.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        };
        measure([&] { (void)GuideAround(large.Lines(), 60000, 4); });
        Folds folds;
        std::vector<Fold> found;
        measure([&] { found = FindFolds(LanguageOf("a.cpp"), large.Lines()); });
        folds.Follow({0, 0}, static_cast<int>(large.Lines().size()));
        measure([&] { folds.Take(std::move(found)), folds.SetAll(true); });
        folds.Set(0, false);
        measure([&] { for (int i = 0; i < 100; ++i) (void)folds.LineAt(folds.RowOf(50000 + i)); });
        folds.SetAll(false);
        measure([&] { for (int i = 0; i < 10; ++i) (void)folds.Leads(119000, 5); });
        measure([&] { folds.Follow({60000, 60000}, static_cast<int>(large.Lines().size()) + 1); });
    } else if (what == "wrap pace") {
        const auto measure = [&](const auto& work) {
            const auto start = std::chrono::steady_clock::now();
            work();
            answer.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        };
        for (const std::string line : {"    int short = 1;", "    a line of words that is longer than the window is wide, so that it needs three rows in all of them, and none is a word that has to be cut"}) {
            const std::vector<std::string> lines(100000, line);
            Folds folds;
            folds.Follow({0, 0}, static_cast<int>(lines.size()));
            measure([&] { folds.Wrap([&](int at) { return BreaksOf(lines[static_cast<size_t>(at)], 60, ColumnsOf); }); });
            measure([&] { folds.Follow({50000, 49999}, static_cast<int>(lines.size())); });
        }
        std::string words, emoji;
        while (words.size() < 1000000) words += "word ";
        while (emoji.size() < 1000000) emoji += "\xF0\x9F\x98\x80";
        for (const std::string& line : {words, std::string(1000000, 'x'), emoji}) measure([&] { (void)BreaksOf(line, 60, ColumnsOf); });
    } else if (what == "symbols") {
        for (const Symbol& symbol : FindSymbols(language, buffer.Lines())) answer.push_back(symbol.name);
    } else if (what == "save") {
        buffer.Type("// new\n");
        answer = WithTabsOf(buffer.Text(), text, IndentSize());
    } else if (what == "tabs") {
        const TabbedLines tabs(text, IndentSize());
        for (const std::string& line : buffer.Lines()) answer.push_back(tabs.StartsIn(line));
        answer.push_back(tabs.StartsIn("         new"));
    } else if (what == "edit") {
        const auto note = [&] { answer.push_back({buffer.Text(), buffer.TakeChanged().first}); };
        note();
        buffer.MoveTo({1, 0}, false);
        buffer.Type("x"), buffer.Type("y");
        note();
        buffer.Undo();
        note();
        buffer.Redo();
        note();
        buffer.CopyLines(1);
        note();
    } else if (what == "run") {
        answer = Run(Json::parse(text));
    } else if (what == "rounds") {
        answer = DifferentRounds(1000);
    }
    std::fputs(answer.dump(-1, ' ', false, Json::error_handler_t::replace).c_str(), stdout);
}
