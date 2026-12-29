#pragma once
#include "platform/json_text.h"
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class App;
class Conversation;

/// Name of the tab.
inline constexpr std::string_view kBoardDocument = "Board";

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
    std::vector<BoardItem> waiting;
    std::vector<std::string> queue;
    std::vector<BoardLine> lines;
};

/// What waits for the person, and what comes next, for the conversations of this window. The agents at work are not kept
/// here: the page takes them from the conversations. An answer is a word of the person, so only the page gives one.
class Board {
public:
    /// The file of this folder, in the data of the editor and never in the project. Empty keeps nothing. A window that is
    /// `driven` by steps shows the board and takes no answer.
    void Open(std::filesystem::path file, bool isDriven);
    /// Gives the answers to their conversations, and keeps what changed.
    void Update(App& app);
    /// Writes what is not in the file yet, before the window ends.
    void Keep();
    /// What the tool of the agents changes: only the lists that are `given`. Throws std::runtime_error with what is wrong.
    void Change(const App& app, const Conversation& chat, const Json& given);

    /// The parts whose conversations are open, in the order of their tabs.
    std::vector<BoardPart*> Parts(const App& app);
    /// How many things have no answer yet.
    size_t Waiting(const App& app);

    // ─── Only for the page, where the person clicks ──────────────────────
    /// The answer goes out a moment later, with the others of that moment. Another answer takes the place of the one before.
    /// Gives why it is not taken, empty when it is.
    std::string Answer(BoardItem& item, const std::string& answer);
    void Changed() { m_hasChanged = true; }

private:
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
