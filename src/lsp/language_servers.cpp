#include "lsp/language_servers.h"
#include "agent/agent_link.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "lsp/answers.h"
#include "lsp/json_read.h"
#include "lsp/protocol.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <imgui.h>
#include <iterator>
#include <ranges>
#include <thread>

namespace next {
namespace {

constexpr std::size_t kMostText = 1 << 20;
constexpr std::size_t kMostOfLine = 200;
constexpr double kQuiet = 0.2;       // seconds after the last change before the text goes
constexpr double kWithoutFiles = 30; // seconds before a server that nobody needs stops
constexpr const char* kOff = "off";   // in the place of a program, for one language
constexpr double kFallsCount = 180;  // seconds that a fall counts
constexpr double kPauses[] = {1, 5, 25};
constexpr std::chrono::seconds kPatience{5};
constexpr std::chrono::seconds kPatienceToGo{15}; // the person asked for it, and a server reads many files for it

/// By CodeQuestion::Kind: how the protocol calls it, and what a server says that knows it.
struct Feature {
    const char* method;
    const char* capability;
};
constexpr Feature kFeatures[CodeQuestion::kKinds] = {
    {"textDocument/completion", "completionProvider"},
    {"textDocument/hover", "hoverProvider"},
    {"textDocument/definition", "definitionProvider"},
    {"textDocument/signatureHelp", "signatureHelpProvider"},
    {"textDocument/references", "referencesProvider"},
    {"textDocument/formatting", "documentFormattingProvider"},
    {"textDocument/rename", "renameProvider"},
};

/// The ones that are commands, which are there only while a server knows them.
constexpr CodeQuestion::Kind kAsked[] = {CodeQuestion::Kind::Definition, CodeQuestion::Kind::References, CodeQuestion::Kind::Format, CodeQuestion::Kind::Rename};

bool Knows(const LanguageClient& client, CodeQuestion::Kind kind) {
    const Json& can = At(client.Capabilities(), kFeatures[static_cast<std::size_t>(kind)].capability);
    return client.GetStage() == LanguageClient::Stage::Ready && (can == true || can.is_object());
}

bool Has(const Json& letters, const std::string& letter) { return letters.is_array() && std::ranges::contains(letters, Json(letter)); }
bool IsOfWord(const std::string& letter) { return letter.empty() || letter == "_" || static_cast<unsigned char>(letter.front()) >= 0x80 || std::isalnum(static_cast<unsigned char>(letter.front())); }

/// The name that the editor has for a file: the one of its tab, or without the folder when it is in it.
std::string TabNameOf(const App& app, const std::filesystem::path& file) {
    const std::string key = FileKeyOf(file), folder = FileKeyOf(app.folder) + "/";
    for (const Document& document : app.documents)
        if (!document.path.empty() && FileKeyOf(app.folder / PathFrom(document.path)) == key) return document.path;
    return key.starts_with(folder) ? PathText(std::filesystem::path(file.wstring().substr(app.folder.wstring().size() + 1))) : PathText(file);
}

void GoTo(App& app, const ServerPlace& place) {
    const std::string name = TabNameOf(app, place.file);
    const bool isNew = !std::ranges::contains(app.documents, name, &Document::path);
    app.OpenText(name, place.line + 1);
    auto* code = dynamic_cast<CodeEditor*>(app.ActiveEditor());
    if (!code || FileKeyOf(app.folder / PathFrom(code->Path())) != FileKeyOf(place.file)) return;
    const std::vector<std::string>& lines = code->Buffer().Lines();
    const int line = std::min(place.line, static_cast<int>(lines.size()) - 1);
    std::string read = lines[static_cast<std::size_t>(line)];
    if (isNew) { // the server read the file, where a tab is one sign and not the spaces of the buffer
        const std::string& disk = *code->OnDisk();
        std::size_t from = 0;
        for (int i = 0; i < line; ++i) from = disk.find('\n', from) + 1;
        read = disk.substr(from, disk.find_first_of("\r\n", from) - from);
    }
    code->Buffer().MoveTo({line, static_cast<int>(AsShown(read.substr(0, static_cast<std::size_t>(BytesFromUnits(read, place.units))), IndentSize()).size())}, false);
    code->Focus();
}

void GoTo(App& app, const LanguageClient::Answer& answer) {
    const std::vector<ServerPlace> places = answer ? PlacesFrom(*answer) : std::vector<ServerPlace>();
    std::error_code problem;
    const auto place = std::ranges::find_if(places, [&](const ServerPlace& each) { return std::filesystem::is_regular_file(each.file, problem); });
    if (place == places.end()) return app.Notify(LogLevel::Info, "Editor", answer ? "No definition was found" : "No definition was found: " + answer.error());
    GoTo(app, *place);
}

/// The answer to a format, as one step of undo.
void TakeFormat(App& app, CodeEditor& code, const CodeQuestion& question, const LanguageClient::Answer& answer) {
    const auto say = [&](const std::string& why) { app.Notify(LogLevel::Info, "Editor", code.File() + " was not formatted: " + why); };
    if (!answer) return say(answer.error());
    TextBuffer& buffer = code.Buffer();
    if (buffer.Revision() != question.revision) return say("its text changed in the meantime");
    const auto edits = EditsFrom(*answer);
    if (!edits) return say(edits.error());
    const auto changes = ChangesIn(buffer.Lines(), *edits, IndentSize());
    if (!changes) return say(changes.error());
    const Position cursor = buffer.cursor;
    if (!buffer.ReplaceMany(*changes, "Format")) return;
    // Some servers answer with the whole text, and the cursor would go to its end.
    if (changes->size() == 1 && changes->front().from < cursor && cursor < changes->front().to) buffer.MoveTo(buffer.Clamp(cursor), false);
}

/// The places with the text of their lines, for another thread: it reads the files that are not in `given`.
std::vector<FoundPlace> Listed(const std::vector<ServerPlace>& places, const std::vector<GivenText>& given, const std::filesystem::path& folder) {
    std::map<std::string, std::vector<std::string>> texts;
    for (const GivenText& each : given) texts[FileKeyOf(each.file)] = each.lines;
    std::vector<FoundPlace> list;
    for (const ServerPlace& place : places) {
        std::error_code problem;
        const std::string key = FileKeyOf(place.file);
        if (!texts.contains(key)) {
            if (!std::filesystem::is_regular_file(place.file, problem)) continue;
            const bool isSmall = std::filesystem::file_size(place.file, problem) <= kMostText && !problem;
            const std::string text = isSmall ? ReadFile(place.file) : "";
            std::vector<std::string>& lines = texts[key];
            if (IsText(text))
                for (const auto part : std::views::split(text, '\n')) lines.emplace_back(part.begin(), part.end());
        }
        const std::vector<std::string>& lines = texts[key];
        std::string line = static_cast<std::size_t>(place.line) < lines.size() ? lines[static_cast<std::size_t>(place.line)] : "";
        line.erase(0, std::min(line.find_first_not_of(" \t"), line.size()));
        while (!line.empty() && static_cast<unsigned char>(line.back()) <= ' ') line.pop_back();
        std::ranges::replace(line, '\t', ' ');
        if (line.size() > kMostOfLine) line.resize(static_cast<std::size_t>(BytesFromUnits(line, UnitsFromBytes(line, static_cast<int>(kMostOfLine)))));
        const std::filesystem::path inside = place.file.lexically_relative(folder.lexically_normal());
        const std::string name = PathText(inside.empty() || *inside.begin() == ".." ? place.file : inside);
        list.push_back({line.empty() ? name : line, std::format("{}:{}", name, place.line + 1), [place](App& app) { GoTo(app, place); }});
    }
    return list;
}

struct Candidate {
    const wchar_t* program;
    std::vector<std::string> arguments;
};

/// Finds the program, in another thread. `own` is what the person wrote in the settings.
PipedProgram::Launch FindServer(const std::string& own, const std::vector<Candidate>& candidates, const char* name) {
    PipedProgram::Launch launch;
    launch.folder = HomeOfUser(); // not the project, which could have a program with the name of a usual one
    if (std::vector<std::string> words = SplitCommandLine(own); !words.empty()) {
        std::filesystem::path program = PathFrom(words.front());
        words.erase(words.begin());
        if (!program.is_absolute() && program.extension() != ".py") program = program.has_extension() ? FindProgram(program.wstring().c_str()) : FindCliOnSystem({PathText(program) + ".exe", PathText(program) + ".cmd"});
        std::error_code problem;
        if (!std::filesystem::is_regular_file(program, problem) || !PrepareProgramLaunch(program, words)) launch.problem = "the program of the settings was not found";
        launch.program = program, launch.arguments = std::move(words);
        return launch;
    }
    for (const Candidate& each : candidates)
        if (launch.program = FindProgram(each.program); !launch.program.empty()) {
            launch.arguments = each.arguments;
            PrepareProgramLaunch(launch.program, launch.arguments); // npm makes a .cmd, which only cmd runs
            return launch;
        }
    launch.problem = std::string(name) + " is not installed";
    return launch;
}

std::string TextOf(const CodeEditor& editor) {
    std::string text;
    for (const std::string& line : editor.Buffer().Lines()) {
        if (text.size() > kMostText) break;
        if (&line != &editor.Buffer().Lines().front()) text += '\n';
        text += line;
    }
    return text;
}

CodeProblem ProblemIn(const std::vector<std::string>& lines, const ServerProblem& found) {
    const int last = static_cast<int>(lines.size()) - 1;
    const auto place = [&](int line, int units) {
        if (line > last) return Position{last, static_cast<int>(lines[static_cast<std::size_t>(last)].size())};
        line = std::max(line, 0);
        return Position{line, BytesFromUnits(lines[static_cast<std::size_t>(line)], units)};
    };
    const Position from = place(found.line, found.from);
    return {from.line + 1, found.text, found.source, static_cast<ProblemLevel>(found.severity - 1), from, std::max(from, place(found.endLine, found.end))};
}

} // namespace

struct LanguageServers::Kind {
    const char* name;
    const char* setting;
    std::vector<std::pair<const char*, const char*>> languages; // of the editor, and of the protocol
    std::vector<Candidate> candidates;
    /// Why it misses places when it read no index. Empty for one that looks at the files when it is asked.
    const char* withoutIndex = "";
};

struct LanguageServers::File {
    std::weak_ptr<Editor> editor;
    std::filesystem::path path;
    std::string key;
    const char* language = "";
    /// Of the buffer when the server got it, and when a change was seen.
    int sentRevision = -1;
    int seenRevision = -1;
    double changedAt = 0;
    int version = 0;
    std::size_t lines = 0;
    bool isOpen = false;
    bool isSeen = false;
    /// The question of each kind that the server has now.
    std::array<int, CodeQuestion::kKinds> asked{};
};

struct LanguageServers::Server {
    explicit Server(Kind given) : kind(std::move(given)) {}
    Kind kind;
    std::string own;
    std::unique_ptr<LanguageClient> client;
    std::map<const CodeEditor*, File> files;
    std::vector<double> falls;
    double startsAt = 0;
    double emptySince = 0;
    bool isOff = false;
    bool needsTrust = false;
    std::string notice;
};

LanguageServers::LanguageServers() {
    const unsigned int threads = std::max(1u, std::thread::hardware_concurrency() / 4);
    m_servers.push_back(std::make_unique<Server>(Kind{"clangd", "code.cpp-server", {{"C++", "cpp"}, {"C", "c"}}, {{L"clangd.exe", {"--log=error", "-j=" + std::to_string(threads)}}}, "clangd knows only the open files here, so places in the others can be missing. It needs a compile_commands.json of the project"}));
    m_servers.push_back(std::make_unique<Server>(Kind{"A language server for Python",
                                                      "code.python-server",
                                                      {{"Python", "python"}},
                                                      {{L"basedpyright-langserver.exe", {"--stdio"}}, {L"basedpyright-langserver.cmd", {"--stdio"}}, {L"pyright-langserver.exe", {"--stdio"}}, {L"pyright-langserver.cmd", {"--stdio"}}, {L"pylsp.exe", {}}},
                                                      ""}));
}

LanguageServers::~LanguageServers() = default;

void LanguageServers::StopAll() {
    for (const std::unique_ptr<Server>& server : m_servers) {
        for (auto& [editor, file] : server->files)
            if (const std::shared_ptr<Editor> held = file.editor.lock()) {
                static_cast<CodeEditor*>(held.get())->SetServerProblems({});
                for (const CodeQuestion::Kind kind : kAsked) static_cast<CodeEditor*>(held.get())->View().SetHelps(kind, false);
            }
        *server = Server(std::move(server->kind));
    }
}

void LanguageServers::Restart() { StopAll(); }

void LanguageServers::Update(App& app) {
    if (std::optional<std::vector<FoundPlace>> places = m_references.Take()) {
        if (places->empty()) app.Notify(LogLevel::Info, "Editor", m_gap.empty() ? "No references were found" : "No references were found. " + m_gap);
        else app.foundPlaces = std::move(*places), app.foundGap = m_gap, app.openPalette = "";
    } else if (m_references.IsWorking()) app.host.WakeIn(0.03);
    if (!GetSettings().On("code.language-servers") || !app.HasFolder()) {
        if (std::ranges::any_of(m_servers, [](const auto& server) { return !server->files.empty() || server->client; })) StopAll();
        return;
    }
    const double now = ImGui::GetTime();
    for (const std::unique_ptr<Server>& server : m_servers) {
        if (const std::string own = GetSettings().Text(server->kind.setting); own != server->own) {
            *server = Server(std::move(server->kind)); // its files come again below
            server->own = own;
        }
        Follow(app, *server, now);
        Begin(app, *server, now);
        if (server->client) server->client->Update(), Take(app, *server);
        Ask(app, *server);
        if (!server->client) continue;
        if (server->client->GetStage() == LanguageClient::Stage::Ended) Ended(app, *server, now);
        else Send(app, *server, now);
        if (!server->client) continue;
        if (const auto wait = server->client->WaitTime()) app.host.WakeIn(std::chrono::duration<double>(*wait).count());
    }
}

/// Finds the files that are open now, and moves their problems with the lines.
void LanguageServers::Follow(App& app, Server& server, double now) {
    for (auto& [editor, file] : server.files) file.isSeen = false;
    for (const Document& document : app.documents) {
        const auto* code = dynamic_cast<const CodeEditor*>(document.editor.get());
        if (!code || document.path.empty()) continue;
        const auto language = std::ranges::find(server.kind.languages, code->Speech().name, [](const auto& each) { return std::string_view(each.first); });
        if (language == server.kind.languages.end() || !code->CanSave() || PathFrom(document.path).is_absolute()) continue; // outside of the folder
        const auto known = server.files.find(code);
        if (known != server.files.end() && !known->second.editor.expired()) {
            known->second.isSeen = true;
            continue;
        }
        File& file = server.files[code];
        if (file.isOpen && server.client) server.client->Close(file.path); // another one was at the same address
        file = {};
        file.editor = document.editor, file.path = app.folder / PathFrom(document.path), file.key = FileKeyOf(file.path), file.language = language->second, file.isSeen = true;
        file.lines = code->Buffer().Lines().size();
    }
    std::erase_if(server.files, [&](const auto& each) {
        if (!each.second.isSeen && each.second.isOpen && server.client) server.client->Close(each.second.path);
        return !each.second.isSeen;
    });
    if (!server.files.empty()) server.emptySince = now;
    for (auto& [code, file] : server.files) {
        const int revision = code->Buffer().Revision();
        if (file.seenRevision == revision) continue;
        file.seenRevision = revision, file.changedAt = now;
        const std::size_t lines = code->Buffer().Lines().size(), before = std::exchange(file.lines, lines);
        if (lines != before) static_cast<CodeEditor*>(file.editor.lock().get())->MoveServerProblems(static_cast<int>(lines) - static_cast<int>(before));
    }
}

void LanguageServers::Begin(App& app, Server& server, double now) {
    if (server.own == kOff) return;
    server.needsTrust = !server.files.empty() && !app.chat.IsTrusted();
    if (server.client || server.files.empty() || server.isOff || server.needsTrust) return;
    if (now < server.startsAt) return app.host.WakeIn(server.startsAt - now);
    LanguageClient::Setup setup;
    setup.root = app.folder;
    setup.wake = [host = &app.host] { host->Wake(); };
    setup.find = [own = server.own, candidates = server.kind.candidates, name = server.kind.name] { return FindServer(own, candidates, name); };
    server.client = std::make_unique<LanguageClient>(std::move(setup));
    for (auto& [code, file] : server.files) file.isOpen = false, file.sentRevision = -1, file.asked = {};
}

void LanguageServers::Send(App& app, Server& server, double now) {
    LanguageClient& client = *server.client;
    if (client.GetStage() == LanguageClient::Stage::Ready) server.notice.clear();
    if (server.files.empty()) {
        if (now - server.emptySince >= kWithoutFiles) client.Stop();
        else app.host.WakeIn(server.emptySince + kWithoutFiles - now);
        return;
    }
    for (auto& [code, file] : server.files) {
        const int revision = code->Buffer().Revision();
        if (file.sentRevision == revision) continue;
        if (const double due = file.changedAt + kQuiet; file.isOpen && now < due) {
            app.host.WakeIn(due - now);
            continue;
        }
        if (client.Unsent() > kMostText) {
            app.host.WakeIn(kQuiet); // it is behind. Then it gets only the last text
            continue;
        }
        SendText(client, file, *code);
    }
}

void LanguageServers::SendText(LanguageClient& client, File& file, const CodeEditor& code) {
    file.sentRevision = code.Buffer().Revision();
    std::string text = TextOf(code);
    if (text.size() > kMostText) {
        if (std::exchange(file.isOpen, false)) client.Close(file.path);
        static_cast<CodeEditor*>(file.editor.lock().get())->SetServerProblems({});
    } else if (std::exchange(file.isOpen, true)) file.version = client.Change(file.path, std::move(text));
    else client.Open(file.path, file.language, std::move(text)), file.version = 1;
}

bool LanguageServers::SendAll(Server& server) {
    for (auto& [code, file] : server.files) {
        if (file.sentRevision == code->Buffer().Revision()) continue;
        if (server.client->Unsent() > kMostText) return false;
        SendText(*server.client, file, *code);
    }
    return true;
}

std::vector<GivenText> LanguageServers::TextsOf(const Server& server) {
    std::vector<GivenText> texts;
    for (const auto& [code, file] : server.files)
        if (file.isOpen) texts.push_back({file.path, code->Buffer().Lines()});
    return texts;
}

std::string LanguageServers::NameOf(const App& app, const std::string& path) { return TabNameOf(app, app.folder / PathFrom(path)); }

LanguageServers::Knowledge LanguageServers::KnowledgeOf(const CodeEditor& code) const {
    for (const std::unique_ptr<Server>& server : m_servers) {
        if (!server->client || !server->files.contains(&code)) continue;
        Knowledge known{.index = server->client->GetIndex(), .gap = {}};
        if (known.index.isReading) known.gap = std::format("The language server still reads the project{}, so places can be missing", known.index.percent ? std::format(" ({}%)", *known.index.percent) : "");
        else if (!known.index.begun) known.gap = server->kind.withoutIndex;
        return known;
    }
    return {};
}

bool LanguageServers::AskRename(App& app, CodeEditor& code, Position at, const std::string& name, int number) {
    for (const std::unique_ptr<Server>& server : m_servers) {
        const auto found = server->files.find(&code);
        if (found == server->files.end() || !server->client || !Knows(*server->client, CodeQuestion::Kind::Rename)) continue;
        if (!SendAll(*server) || !found->second.isOpen) return false;
        Ask(app, *server, found->second, {CodeQuestion::Kind::Rename, number, code.Buffer().Revision(), at, "", name});
        return true;
    }
    return false;
}

void LanguageServers::ShowReferences(App& app, const LanguageClient::Answer& answer, std::vector<GivenText> given) {
    if (!answer) return app.Notify(LogLevel::Info, "Editor", "No references were found: " + answer.error());
    m_references.Start([places = PlacesFrom(*answer), given = std::move(given), folder = app.folder] {
        try {
            return Listed(places, given, folder);
        } catch (const std::exception&) { // a file that goes away while it is read
            return std::vector<FoundPlace>();
        }
    });
}

void LanguageServers::Ask(App& app, Server& server) {
    for (auto& [code, file] : server.files) {
        const std::shared_ptr<Editor> held = file.editor.lock();
        CodeView& view = static_cast<CodeEditor*>(held.get())->View();
        const bool isReady = server.client && server.client->GetStage() == LanguageClient::Stage::Ready;
        for (const CodeQuestion::Kind kind : kAsked) view.SetHelps(kind, isReady && Knows(*server.client, kind));
        // Also when nobody answers: an old question would open a list from nowhere.
        for (const CodeQuestion& question : view.TakeQuestions()) {
            if (isReady && (file.sentRevision != code->Buffer().Revision() || !file.isOpen) && server.client->Unsent() <= kMostText) SendText(*server.client, file, *code);
            if (isReady && file.isOpen && file.sentRevision == code->Buffer().Revision()) Ask(app, server, file, question);
            else if (question.kind == CodeQuestion::Kind::Signature) view.OfferSignature(question.number, {});
        }
    }
}

void LanguageServers::Ask(App& app, Server& server, File& file, const CodeQuestion& question) {
    using enum CodeQuestion::Kind;
    LanguageClient& client = *server.client;
    const std::shared_ptr<Editor> held = file.editor.lock();
    auto* code = static_cast<CodeEditor*>(held.get());
    const Feature& feature = kFeatures[static_cast<std::size_t>(question.kind)];
    const Json& can = At(client.Capabilities(), feature.capability);
    const bool isSign = Has(At(can, "triggerCharacters"), question.letter);
    Json context;
    bool isAsked = Knows(client, question.kind);
    if (question.kind == Suggestions) {
        isAsked = isAsked && (isSign || IsOfWord(question.letter));
        context = {{"triggerKind", isSign ? 2 : 1}};
        if (isSign) context["triggerCharacter"] = question.letter;
    } else if (question.kind == Signature) {
        isAsked = isAsked && (isSign || question.letter.empty());
        context = {{"triggerKind", isSign ? 2 : 3}, {"isRetrigger", !isSign}};
        if (isSign) context["triggerCharacter"] = question.letter;
    }
    if (question.kind == References) context = {{"includeDeclaration", true}}, isAsked = isAsked && SendAll(server);
    if (!isAsked) {
        if (question.kind == Signature) code->View().OfferSignature(question.number, {});
        return;
    }
    int& asked = file.asked[static_cast<std::size_t>(question.kind)];
    client.Cancel(asked);
    const std::string& line = code->Buffer().Lines()[static_cast<std::size_t>(question.at.line)];
    Json params{{"textDocument", {{"uri", AddressOf(file.path)}}}, {"position", {{"line", question.at.line}, {"character", UnitsFromBytes(line, question.at.column)}}}};
    if (!context.is_null()) params["context"] = std::move(context);
    if (question.kind == CodeQuestion::Kind::Format) params.erase("position"), params["options"] = {{"tabSize", IndentSize()}, {"insertSpaces", true}};
    if (question.kind == Rename) params["newName"] = question.name;
    std::vector<GivenText> given = question.kind == References || question.kind == Rename ? TextsOf(server) : std::vector<GivenText>();
    const bool isPatient = std::ranges::contains(kAsked, question.kind);
    asked = client.Ask(feature.method, std::move(params), [this, &app, editor = file.editor, question, given = std::move(given), then = KnowledgeOf(*code).index](const LanguageClient::Answer& answer) {
        if (question.kind == Rename) return rename.Take(app, question.number, answer, given);
        const std::shared_ptr<Editor> still = editor.lock();
        if (!still) return;
        auto* asker = static_cast<CodeEditor*>(still.get());
        if (question.kind == Definition) {
            if (app.ActiveEditor() == asker) GoTo(app, answer); // and not when the person went to another tab meanwhile
            return;
        }
        if (question.kind == References) {
            if (app.ActiveEditor() != asker) return;
            const Knowledge now = KnowledgeOf(*asker);
            m_gap = now.gap;
            if (m_gap.empty() && (then.isReading || then.begun != now.index.begun)) m_gap = "The language server read the project while it looked, so places can be missing. Ask again";
            ShowReferences(app, answer, given);
            return;
        }
        if (question.kind == CodeQuestion::Kind::Format) return TakeFormat(app, *asker, question, answer);
        if (asker->Buffer().Revision() != question.revision) return;
        static const Json none;
        const Json& found = answer ? *answer : none;
        if (question.kind == Hover) return asker->View().OfferHover(question.number, HoverFrom(found));
        if (question.kind == Signature) return asker->View().OfferSignature(question.number, SignatureFrom(found));
        ServerSuggestions words = SuggestionsFrom(found, asker->Buffer().Lines(), question.at);
        asker->View().OfferSuggestions(question.number, std::move(words.words), words.isWhole);
    }, isPatient ? kPatienceToGo : kPatience);
}

void LanguageServers::Take(App& app, Server& server) {
    for (const std::string& text : server.client->TakeMessages()) app.Log(LogLevel::Warning, server.kind.name, text);
    for (const ServerProblems& each : server.client->TakeProblems()) {
        const auto found = std::ranges::find_if(server.files, [&](const auto& file) { return file.second.key == each.file; });
        if (found == server.files.end()) continue;
        const File& file = found->second;
        const std::vector<std::string>& lines = found->first->Buffer().Lines();
        // Of a text that is no more on the screen. The answer to the last one comes.
        if ((each.version && *each.version < file.version) || file.sentRevision != found->first->Buffer().Revision()) continue;
        std::vector<CodeProblem> problems;
        problems.reserve(each.problems.size());
        for (const ServerProblem& problem : each.problems) problems.push_back(ProblemIn(lines, problem));
        static_cast<CodeEditor*>(file.editor.lock().get())->SetServerProblems(std::move(problems));
    }
}

void LanguageServers::Ended(App& app, Server& server, double now) {
    const std::string reason = server.client->Reason();
    const bool wasFound = !reason.ends_with("is not installed") && !reason.ends_with("was not found");
    server.client.reset();
    for (auto& [code, file] : server.files) static_cast<CodeEditor*>(file.editor.lock().get())->SetServerProblems({});
    if (reason.empty()) return; // it stopped because nobody needed it
    const std::string name = server.kind.name;
    if (!wasFound) {
        server.isOff = true;
        server.notice = reason.starts_with(name) ? reason : name + ": " + reason;
        return;
    }
    std::erase_if(server.falls, [&](double fall) { return now - fall > kFallsCount; });
    const std::size_t count = server.falls.size();
    server.falls.push_back(now);
    server.isOff = count >= std::size(kPauses);
    if (!server.isOff) server.startsAt = now + kPauses[count];
    server.notice = std::format("{} ended: {}. {}", name, reason, server.isOff ? "It ended too often and stays off until the command Language Servers: Restart" : "It starts again");
    app.Log(LogLevel::Warning, name, server.notice);
}

void LanguageServers::FileSaved(const std::string& path) {
    for (const std::unique_ptr<Server>& server : m_servers)
        for (const auto& [code, file] : server->files)
            if (server->client && file.isOpen && code->Path() == path) server->client->Save(file.path, TextOf(*code));
}

std::vector<LanguageServers::Notice> LanguageServers::Notices() const {
    std::vector<Notice> notices;
    for (const std::unique_ptr<Server>& server : m_servers) {
        if (server->files.empty()) continue;
        if (server->needsTrust) notices.push_back({std::string(server->kind.name) + " does not run, because this folder is not trusted", true});
        else if (!server->notice.empty()) notices.push_back({server->notice, false});
    }
    return notices;
}

std::string LanguageServers::State() const {
    Json all = Json::array();
    for (const std::unique_ptr<Server>& server : m_servers)
        if (!server->files.empty() || server->client)
            all.push_back({{"name", server->kind.name}, {"stage", server->client ? static_cast<int>(server->client->GetStage()) : -1}, {"process", server->client ? server->client->ProcessId() : 0}, {"files", server->files.size()}, {"notice", server->notice}, {"needsTrust", server->needsTrust}, {"falls", server->falls.size()}});
    return all.dump();
}

} // namespace next
