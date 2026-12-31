#pragma once
#include "platform/process.h"
#include <array>
#include <memory>
#include <string>
#include <vector>

namespace next {

class App;
class Assistant;
class Conversation;
struct Account;
struct ServerState;

/// The MCP servers of a conversation: their state, on and off, and those that the person adds and removes. Claude Code itself
/// writes and forgets them, for the account of the conversation, so the editor never touches its files.
class ServersPage {
public:
    ServersPage();
    ~ServersPage();
    /// Asks for the list. Called when the page opens.
    void Open(App& app, Assistant& assistant);
    void Draw(App& app, Assistant& assistant);
    /// In every frame of the panel, with another page too: takes what Claude Code answered, and clears the form of a page that was left.
    void Update(App& app, Assistant& assistant, bool isShown);
    /// The form is on the screen. It takes keys, so no agent uses the window meanwhile.
    bool TypesSecret() const;
    /// As a JSON object, for the checks. Of the values it has only how many there are.
    std::string State() const;

private:
    static constexpr size_t kMostValues = 8;
    /// The values of variables and headers, in one place that a crash clears.
    using Values = std::array<std::array<char, 1024>, kMostValues>;
    struct Form {
        std::string name;
        /// A program of this computer, or else an address.
        bool isProgram = true;
        /// Place in the list of who gets it.
        int scope = 0;
        std::string command, arguments, address;
        /// An address of the older kind, which sends its answers as events.
        bool isSse = false;
        std::vector<std::string> names;
        Values values{};
        /// The fields of the values, whose text ImGui keeps.
        std::array<unsigned, kMostValues> fields{};
    };

    void Look(App& app, Assistant& assistant);
    void DrawNews(App& app, Assistant& assistant);
    void DrawForm(App& app, Assistant& assistant);
    void DrawValues();
    void DrawOne(App& app, Assistant& assistant, const ServerState& server);
    void CloseForm();
    void TakeOutValue(size_t index);
    std::string WhyNot() const;
    void Add(App& app, Assistant& assistant);
    void Remove(App& app, Assistant& assistant, const ServerState& server);
    void End(App& app, Assistant& assistant);

    std::unique_ptr<Form> m_form;
    /// The frame that had the form last.
    int m_formSeen = -2;
    /// Server that is about to be removed.
    std::string m_leaving;

    /// `claude mcp`, while it runs.
    ChildProcess m_change;
    bool m_isChanging = false, m_isAdding = false;
    double m_changeUntil = 0;
    std::string m_said;
    /// What the change does, such as "weather was added for all your projects".
    std::string m_does;
    const Conversation* m_changed = nullptr;

    std::string m_news, m_problem;
    /// The problem that was scrolled to.
    std::string m_shownProblem;
    /// The conversation does not know the change yet.
    bool m_waitsForStart = false;
    /// Servers that still connect are asked for again, this many times more.
    int m_looks = 0;
    double m_nextLook = 0;
};

} // namespace next
