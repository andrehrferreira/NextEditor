#pragma once
#include "platform/json_text.h"
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

class App;
class Conversation;
struct BackgroundTask;
struct RunningAgent;

/// Name of the tab.
inline constexpr std::string_view kBoardDocument = "Board";
/// Begins the message with the answers of the person.
inline constexpr std::string_view kBoardAnswers = "My answers on the board:";

/// Something that goes on now, in words that the person understands.
struct BoardWork {
    std::string title;
    /// One line: what it does now.
    std::string text;
    /// The agent or the command in the background that does it, as the conversation named it. It is shown while that works.
    /// Empty for work that only the conversation knows, which stays until it takes it away.
    std::string agent;
    bool IsOf(const RunningAgent& running) const;
    bool IsOf(const BackgroundTask& task) const;
};

/// Something that waits for the person.
struct BoardItem {
    std::string id;
    std::string text;
    std::string detail;
    /// Ready answers, each one a button.
    std::vector<std::string> options;
    /// A file of the folder or an address, to look at before the answer.
    std::string look;
    /// What the person types and did not send.
    std::string draft;
    /// What the person answered, empty before that.
    std::string answer;
    /// The conversation has the answer.
    bool isSent = false;
    /// When its words came to the screen, so that a click for what was there before answers nothing.
    double since = 0;
    /// The editor asks this and takes the answer. The conversation cannot change it.
    bool isOfEditor = false;
};

/// A line that a conversation adds, such as a number that it follows.
struct BoardLine {
    std::string text;
    /// "good", "warning", "bad", or empty.
    std::string look;
};

/// What one conversation put on the board.
struct BoardPart {
    /// The tab of the conversation, such as "agent:2", and its session. The number of a tab can go to another conversation.
    std::string chat;
    std::string session;
    std::vector<BoardWork> work;
    std::vector<BoardItem> waiting;
    std::vector<std::string> queue;
    std::vector<BoardLine> lines;
    /// Lines of the editor about the steps. Not kept.
    std::vector<BoardLine> steps;
    /// What the person took away, by id and text. The conversation gives its whole list each time, and it would come back.
    std::vector<std::string> removed = {};
};

/// What goes on, what waits for the person, and what comes next, for the conversations of this window. Which agents work is
/// not kept here: the page takes that from the conversations. An answer is a word of the person, so only the page gives one.
class Board {
public:
    /// The file of this folder, in the data of the editor and never in the project. Empty keeps nothing. A window that is
    /// `driven` by steps shows the board and takes no answer.
    void Open(std::filesystem::path file, bool isDriven);
    /// Steps press the buttons, with the accounts of the person.
    bool IsDriven() const { return m_isDriven; }
    /// Gives the answers to their conversations, and keeps what changed.
    void Update(App& app);
    /// Writes what is not in the file yet, before the window ends.
    void Keep();
    /// What the tool of the agents changes: only the lists that are `given`. Throws std::runtime_error with what is wrong.
    /// Returns what the conversation has to know about it, empty for nothing.
    std::string Change(const App& app, const Conversation& chat, const Json& given);

    /// The person needs this no more. Its conversation gets no message, which would cost a turn.
    void Remove(const BoardItem& item);

    /// What this conversation put here. Null for nothing.
    BoardPart* PartOf(const App& app, const Conversation& chat);
    /// It asked the person something here that has no answer yet.
    bool Waits(const App& app, const Conversation& chat);
    /// The parts whose conversations are open, in the order of their tabs.
    std::vector<BoardPart*> Parts(const App& app);
    /// How many things have no answer yet.
    size_t Waiting(const App& app);
    /// The conversations that stand still with work left. The conversations keep that, and the board only shows it.
    static std::vector<Conversation*> Stuck(const App& app);

    // ─── A question with which a conversation rests ──────────────────────
    /// Puts it here, with "text" and what else one of `waiting` has. The same one again stays as it is. Throws as Change.
    /// The list of the conversation does not take it away: its answer does, or other words of the person.
    /// One that the conversation put here itself and that has no answer stands for it: the same options, and the same text too when they are as short as Yes and No. It gets the picture when it has none. Gives the text of that one, else nothing.
    std::string AskOfWork(const App& app, const Conversation& chat, Json question);
    void WithdrawOfWork(const App& app, const Conversation& chat);

    // ─── What the editor itself asks ─────────────────────────────────────
    /// A question of the editor beside this conversation. The same id again asks afresh. Its id begins with "step:".
    void AskOfEditor(const App& app, const Conversation& chat, BoardItem item);
    void Withdraw(std::string_view id);
    /// Id and answer of each question of the editor that the person answered. They leave the board.
    std::vector<std::pair<std::string, std::string>> TakeAnswersOfEditor();
    void ShowSteps(const App& app, const Conversation& chat, std::vector<BoardLine> lines);

    // ─── Only for the page, where the person clicks ──────────────────────
    /// The answer goes out a moment later, with the others of that moment. Another answer takes the place of the one before.
    /// Gives why it is not taken, empty when it is.
    std::string Answer(BoardItem& item, const std::string& answer);
    void Changed() { m_hasChanged = true; }

private:
    /// Makes the part when there is none.
    BoardPart& PartFor(const App& app, const Conversation& chat);
    void Send(App& app);
    void Save();

    std::filesystem::path m_file;
    std::vector<BoardPart> m_parts;
    /// It came to the front by itself once, in this folder.
    bool m_wasShown = false;
    bool m_hasChanged = false;
    bool m_isDriven = false;
    double m_saveAt = 0;
    /// When the answers go out, 0 for none.
    double m_sendAt = 0;
};

} // namespace next
