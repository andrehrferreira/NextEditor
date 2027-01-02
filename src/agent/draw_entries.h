#pragma once
#include "agent/pictures.h"
#include "agent/text_page.h"
#include "agent/timeline.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

class App;

/// Which entries a view shows. The chat has what the person and Claude say to each other, and the work beside it has the
/// rest: tools, thoughts and agents, with each message of the person as the title of its turn.
enum class EntryShow { All, Chat, Work };

/// A small face made from a name: the same name always has the same face, and others have faces unlike it, so that the
/// person tells at a glance who did a step.
struct AgentFace {
    ImU32 tint = 0;
    int head = 0;
    int eyes = 0;
    int mouth = 0;
    /// Nothing, an antenna, or cheeks.
    int extra = 0;
    /// Such as "c2h1e3m0x1", for the checks.
    std::string Code() const;
};
AgentFace FaceOf(std::string_view name);
/// That of the conversation itself, the same always and grey, a colour that no agent has.
AgentFace MainFace();
void DrawFace(ImDrawList* draw, ImVec2 center, float size, const AgentFace& face, float alpha = 1);
/// The agents that did something in the conversation, by their names, in the order in which they began.
std::vector<std::string> AgentsIn(const std::vector<ChatEntry>& entries);

/// One entry as a view shows it. In the work the steps of the agents go between those of the conversation, by time.
struct EntryRow {
    ChatEntry* entry = nullptr;
    /// Of the entry in the list of the conversation, or of the use of the Agent tool that it is a step of.
    size_t index = 0;
    /// The use of the Agent tool whose step it is, null for a step of the conversation itself.
    const ChatEntry* agent = nullptr;
    /// Files read one after another, which the work shows as one line: all of them, with `entry` first. Empty for one alone.
    std::vector<ChatEntry*> reads = {};
};

/// The feed of the work has texts, pictures, edits, reads of files, agents, and what failed or waits for the person. The
/// other steps are hidden, apart from those of a turn that the person opened.
struct WorkFeed {
    std::vector<EntryRow> rows;
    std::vector<EntryRow> hidden;
};

/// What the person did with an entry.
struct EntryAction {
    /// ShowWork goes to the work of the turn of the message at `index`, and ShowMessage to that message in the chat.
    enum class Kind { None, OpenLink, Fork, Rewind, RewindFiles, RewindBoth, StopTask, ShowWork, ShowMessage };
    Kind kind = Kind::None;
    /// The link, or the task.
    std::string text;
    size_t index = 0;
};

/// The messages of a conversation: a line at the left with a dot for each step, as in the extension of VS Code.
class EntryView {
public:
    EntryView(App& app, TextPage& page, PictureShelf& pictures) : m_app(app), m_page(page), m_pictures(pictures) {}

    /// False for the conversation of an agent, which nobody can fork or take back.
    bool canGoBack = true;
    EntryShow show = EntryShow::All;
    /// Whose steps the work shows: all when empty, "" for those of the conversation, or the name of one agent.
    std::optional<std::string> owner;
    /// The agents that work now, for what the face of each one tells.
    const std::vector<RunningAgent>* agents = nullptr;
    /// The first entry in sight, by its number, and where it was drawn, for the checks of what moves on the screen.
    uint64_t firstSeen = 0;
    float firstTop = 0;

    /// Measures the entries that changed and those that were never drawn, unseen and before the window that scrolls, so that
    /// the window can take its height and its place in the same frame. `from` and `to` are what is in sight, from the first entry.
    struct Heights {
        float all = 0;
        /// How much what is over the first whole entry in sight grew.
        float above = 0;
        /// The person opened or closed one.
        bool isFolded = false;
    };
    Heights Measure(std::vector<ChatEntry>& entries, float width, bool isWorking, float from, float to);
    /// Draws those in sight. Heights of the others are what they were when they were last drawn.
    EntryAction Draw(std::vector<ChatEntry>& entries, float width, bool isWorking);
    /// What a view shows, in its order.
    static std::vector<EntryRow> RowsOf(std::vector<ChatEntry>& entries, EntryShow show, const std::optional<std::string>& owner = {});
    static WorkFeed FeedOf(std::vector<ChatEntry>& entries, const std::optional<std::string>& owner);
    /// Where an entry begins, from the start of the first one.
    static float TopOf(std::vector<ChatEntry>& entries, size_t index, EntryShow show = EntryShow::All, const std::optional<std::string>& owner = {});
    static float HeightOf(const ChatEntry& entry, EntryShow show = EntryShow::All);
    /// Tools and thoughts of the turn that begins with the message at `index`.
    static size_t WorkOf(const std::vector<ChatEntry>& entries, size_t index);

private:
    static bool IsHidden(const ChatEntry& entry, EntryShow show);
    /// Those of the work are not yet chosen for the feed.
    static std::vector<EntryRow> AllRowsOf(std::vector<ChatEntry>& entries, EntryShow show, const std::optional<std::string>& owner);
    /// A message of the person in the work, drawn as one line over its turn.
    static bool IsTurn(const ChatEntry& entry, EntryShow show) { return show == EntryShow::Work && entry.kind == ChatEntry::Kind::Person; }
    void DrawTurn(ChatEntry& entry, float width, size_t index);
    /// `isEnd` is that of a message, or of the whole answer to one.
    bool IsMeasured(const EntryRow& row, float width, bool isEnd, const std::string& speaker) const;
    void KeepHeight(const EntryRow& row, float width, float height, bool isEnd, const std::string& speaker) const;
    float KnownHeight(const ChatEntry& entry) const;
    /// If the entry in this row is the last of what was said to one message.
    static bool IsEnd(const std::vector<EntryRow>& rows, size_t row, bool isWorking);
    /// Who did this step, when it is not who did the one before. Empty for no name over it.
    std::string SpeakerOf(const std::vector<EntryRow>& rows, size_t row) const;
    void DrawOne(std::vector<ChatEntry>& entries, const EntryRow& row, float width, bool isEnd, const std::string& speaker);
    void DrawPerson(ChatEntry& entry, float width, size_t index);
    void DrawThinking(ChatEntry& entry, float width);
    /// "Read 4 files", which opens the list of them.
    void DrawReads(const EntryRow& row, float width);
    /// The first lines of a text and its pictures small, for the work.
    void DrawStart(ChatEntry& entry, float width);
    /// One line with who sent it, which opens the whole message.
    void DrawRelayed(ChatEntry& entry, float width);
    void DrawTool(ChatEntry& entry, float width);
    void DrawToolTitle(ChatEntry& entry, float width, bool hasBody, bool isOpen);
    void DrawToolBody(ChatEntry& entry, float width);
    void DrawPicture(const LiveTexture& picture, ImVec2 size, const std::string& name);
    void DrawPictures(const std::vector<std::string>& pictures, float width);
    /// Those of a step of the work, all of one height, whatever the size of the pictures.
    void DrawThumbnails(const std::vector<const LiveTexture*>& pictures, float width);
    /// Under an answer: the pictures that it names, and in the chat those that the tools before it gave.
    void DrawSaidPictures(const ChatEntry& entry, float width);
    void DrawInOut(ChatEntry& entry, float width, bool isAll);
    void DrawSteps(ChatEntry& entry, float width);
    void DrawAnswers(const ChatEntry& entry, float width);
    /// "12 more lines" under something that is cut, which opens it.
    void DrawMore(ChatEntry& entry, size_t hidden);
    /// With faces, that of who did the step in place of the dot.
    void DrawDot(const EntryRow& row, bool isFirst, bool isLast, float top, float bottom);
    /// The button that copies something that was said, in its corner while the mouse is over it.
    void DrawCopy(const ChatEntry& entry, ImVec2 from, ImVec2 to);
    /// Under the whole answer to a message: the button that copies all of it, and the time.
    void DrawAnswerEnd(const std::vector<ChatEntry>& entries, size_t index);
    /// Buttons of a message, while the mouse is over it.
    void DrawPersonTools(const ChatEntry& entry, ImVec2 from, ImVec2 to, size_t index);
    void Prepare(ChatEntry& entry) const;
    void Link(std::string link);

    App& m_app;
    TextPage& m_page;
    PictureShelf& m_pictures;
    EntryAction m_action;
    /// In the chat, how many steps of work the message being drawn has, for the line under it that goes to them.
    size_t m_work = 0;
    /// In the chat, pictures that the tools gave since the answer before the one being drawn.
    std::vector<const std::string*> m_toolPictures;
    /// Steps of agents are among those drawn, and each step has the face of who did it.
    bool m_hasFaces = false;
};

/// Whole paths of the pictures that a text names, as a link, in code or as a plain path, and that are there.
std::vector<std::string> PicturesNamed(const App& app, const std::string& text);
/// Files and pictures that go with a message. Returns the one whose X was pressed, or -1.
int DrawAttachments(App& app, PictureShelf& pictures, const std::vector<Attachment>& attachments, float width, bool canRemove);

} // namespace next
