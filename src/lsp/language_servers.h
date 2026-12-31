#pragma once
#include "lsp/client.h"
#include "lsp/edits.h"
#include "lsp/rename_box.h"
#include "platform/later.h"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;
struct FoundPlace;
struct Position;
class CodeEditor;
struct CodeQuestion;
struct ServerPlace;

/// The language servers of the open folder: which of them run, the files that they get, and what they find. The rules are in
/// docs/specs/language-servers.md.
class LanguageServers {
public:
    /// Why a server does not run, for the Problems tab.
    struct Notice {
        std::string text;
        /// The person can change it with the question of trust.
        bool isTrust = false;
    };

    LanguageServers();
    ~LanguageServers();

    /// In every frame. Costs one look at a setting while they are off.
    void Update(App& app);
    /// Ends all of them and starts again, also the ones that fell too often.
    void Restart();
    void FileSaved(const std::string& path);
    std::vector<Notice> Notices() const;
    /// Of the servers that somebody needed, for the tests: name, stage, process, files.
    std::string State() const;

    RenameBox rename;
    /// Asks the server of this file for the changes, and gives them to `rename` with this number. False when nobody can answer now.
    bool AskRename(App& app, CodeEditor& code, Position at, const std::string& name, int number);
    /// The name that the editor has for a file of the folder: the one of its tab when it has one.
    static std::string NameOf(const App& app, const std::string& path);

private:
    struct Kind;
    struct File;
    struct Server;

    void Follow(App& app, Server& server, double now);
    void Begin(App& app, Server& server, double now);
    void Send(App& app, Server& server, double now);
    static void SendText(LanguageClient& client, File& file, const CodeEditor& code);
    /// Takes what the views want to know to the server, with the text of now.
    void Ask(App& app, Server& server);
    void Ask(App& app, Server& server, File& file, const CodeQuestion& question);
    /// Gives the server the last text of all its files, as an answer can be about each of them. False when it is behind.
    static bool SendAll(Server& server);
    static std::vector<GivenText> TextsOf(const Server& server);
    void ShowReferences(App& app, const LanguageClient::Answer& answer, std::vector<GivenText> given);
    void Take(App& app, Server& server);
    void Ended(App& app, Server& server, double now);
    void StopAll();

    std::vector<std::unique_ptr<Server>> m_servers;
    Later<std::vector<FoundPlace>> m_references;
};

} // namespace next
