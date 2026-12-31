#pragma once
#include "agent/accounts_page.h"
#include "agent/background_tasks.h"
#include "agent/spending_page.h"
#include "agent/composer.h"
#include "agent/draw_entries.h"
#include "agent/history_list.h"
#include "agent/pictures.h"
#include "agent/question_box.h"
#include "agent/servers_page.h"
#include "agent/steps_page.h"
#include "agent/text_page.h"
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <string>

namespace next {

class App;
class Assistant;
class Conversation;

/// The panel of the assistant. It is the same at the side of the window and in the middle, as a document.
class AssistantView {
public:
    void Draw(App& app, Assistant& assistant);
    /// The conversation is about to be closed.
    void Forget(const Conversation& tab) { m_places.erase(&tab); }
    /// Files that were dropped on the panel go with the message.
    void Attach(App& app, Assistant& assistant, const std::vector<std::filesystem::path>& files) { m_composer.Attach(app, assistant, files); }
    /// If this point of the screen is over the panel, as it was last drawn.
    bool IsOver(ImVec2 point) const { return m_seen + 1 >= ImGui::GetFrameCount() && point.x >= m_from.x && point.y >= m_from.y && point.x < m_to.x && point.y < m_to.y; }
    /// Puts "@" in the message, or what is selected in the editor.
    void Mention(Assistant& assistant) { m_composer.OpenList(assistant, "@"); }
    /// The page of the accounts and their limits.
    void OpenAccounts(App& app, Assistant& assistant) { OpenPage(app, assistant, Page::Accounts); }
    /// The room that the buttons and the account take beside the tabs of a group, in a row of this width whose tabs need `tabs`.
    /// Without room for all of it, the buttons go into the menu first, then the name of the account.
    float FitTop(const Assistant& assistant, float width, float tabs);
    /// Draws them there. The panel under them is `width` wide.
    void DrawTop(App& app, Assistant& assistant, float width);
    /// The person gives the conversation another name.
    void AskName() { m_opensRename = m_usedTop = true; }
    std::string State() const;
    /// The person fills in a form that can have keys.
    bool TypesSecret() const { return m_servers.TypesSecret(); }

private:
    enum class Page { Chat, Accounts, Servers, Context, Rewind, Agent, Spending, Task, Steps };
    /// What the screen remembers of each conversation.
    struct Place {
        TextPage page;
        /// Goes down with the answer, until the person scrolls up to read.
        bool isAtEnd = true;
        /// Entry to scroll to in the next frame.
        std::optional<size_t> goal;
        /// The one that the keys went to last.
        size_t prompt = 0;
        bool showsTodos = false;
        /// What is quoted goes to a question beside the conversation, and not to the next message.
        bool asksAside = false;
        /// The same for the work beside the chat.
        TextPage workPage;
        bool workIsAtEnd = true;
        /// The window of the steps, known after its first frame.
        ImGuiID workWindow = 0;
        /// Its scroll bar. It is asked for only while the window is drawn: after a minute without that, ImGui frees what the id is made from.
        ImGuiID workBar = 0;
        std::optional<size_t> workGoal;
        /// Whose steps the work shows: all when empty, "" for those of the conversation, or the name of one agent.
        std::optional<std::string> workOwner;
        /// The agents with a chip over the steps, in the order in which they came.
        std::vector<std::string> workChips;
    };

    void DrawMenu(App& app, Assistant& assistant);
    void DrawRename(Assistant& assistant);
    void DrawAccount(App& app, Assistant& assistant);
    void DrawAccountMenu(App& app, Assistant& assistant);

    void DrawChat(App& app, Assistant& assistant);
    void DrawMessages(App& app, Assistant& assistant, Place& place, float height);
    /// The column at the right of the chat, with what Claude does: its steps, agents and list.
    void DrawWorkColumn(App& app, Assistant& assistant, Place& place);
    /// The steps of all the turns, one title for each message of the person.
    void DrawWork(App& app, Assistant& assistant, Place& place, float height);
    /// Over the steps: all of them, those of the conversation, or those of one agent that works now.
    void DrawWorkFilter(Conversation& tab, Place& place, float width);
    void ShowWork(bool shows, bool isWide);
    /// If the work has room for a column of its own, at this width of the panel.
    static bool IsWide(float width);
    /// The message whose answer is being read, over the top of it when it is out of sight.
    void DrawPinned(Place& place, const std::vector<ChatEntry>& entries, float left, float width, float top);
    void DrawWelcome(const App& app, Assistant& assistant, float width);
    void DrawWorking(const Conversation& tab, float left);
    void DrawJump(Place& place, ImVec2 from, ImVec2 to);
    /// The part under the messages: what has to be decided first, and then the box to write.
    void DrawBottom(App& app, Assistant& assistant, Place& place);
    void DrawLimitCard(App& app, Assistant& assistant);
    void DrawLoginCard(Assistant& assistant);
    void DrawTrustCard(Assistant& assistant);
    /// Red: only the person moves it now.
    void DrawStuckCard(Conversation& tab);
    void DrawAgainCard(App& app, Conversation& tab);
    void DrawTodos(const Conversation& tab, Place& place, float width);
    /// The agents and the commands that work now: what each one does, for how long, and a button to stop it.
    /// `rows` is the height of the list, 0 for a few rows.
    /// With a place, a click on an agent shows only its steps in the work, and a button opens its conversation.
    void DrawAgents(App& app, Conversation& tab, float width, float rows = 0, Place* place = nullptr);
    void DrawAgentRow(App& app, Conversation& tab, const RunningAgent& agent, float width, Place* place, const EndedAgent* ended = nullptr, Conversation* own = nullptr);
    void DrawTaskRow(Conversation& tab, const BackgroundTask& task, float width, float height, bool isInColumn);

    void DrawPageTitle(const char* title);
    void DrawContext(App& app, Assistant& assistant);
    void DrawRewind(App& app, Assistant& assistant);
    /// The conversation of one agent, while it works and after.
    void DrawAgent(App& app, Assistant& assistant);
    /// What a command in the background writes, while it works. What was read stays when it is gone.
    void DrawTask(Conversation& tab);

    void Do(App& app, Assistant& assistant, const Composer::Asked& asked);
    void Do(App& app, Assistant& assistant, const EntryAction& action);
    void HandleKeys(App& app, Assistant& assistant, Place& place);
    void KeepKeys();
    void OpenPage(App& app, Assistant& assistant, Page page);

    std::map<const Conversation*, Place> m_places;
    Composer m_composer;
    QuestionBox m_question;
    AccountsPage m_accounts;
    SpendingPage m_spending;
    ServersPage m_servers;
    StepsPage m_steps;
    HistoryList m_history;
    PictureShelf m_pictures;
    Page m_page = Page::Chat;
    /// In a wide panel, the person closed the column of the work.
    bool m_hidesWork = false;
    /// In a narrow one, the work takes the place of the chat.
    bool m_readsWork = false;
    /// The work had a column of its own when it was drawn last.
    bool m_hasColumn = false;
    /// Share of the column that the agents have over the steps, which the person moves with the line between them.
    float m_agentsShare = 0.5f;
    /// The name of a model of OpenRouter that the person types.
    std::string m_otherModel;
    /// And of one of the router.
    std::string m_routerModel;
    /// The use of the tool that started the agent whose conversation is open.
    std::string m_agent;
    /// What is in it, for the checks of the editor.
    std::string m_agentLines;
    Place m_agentPlace;
    /// The command whose output is open, as it was seen last, with the end of what it wrote.
    BackgroundTask m_task;
    std::string m_taskText;
    uintmax_t m_taskSize = 0;
    double m_taskLooks = 0;
    Place m_taskPlace;
    /// What the work shows and the faces of who did it, for the checks of the editor.
    std::string m_workState;
    /// For the checks: how the work moved on the screen, one line for each frame that is unlike the one before it.
    struct WorkFrame {
        int frame = 0;
        /// From the end of the steps to the end of the window, 0 for a list that shows its end.
        int below = 0;
        uint64_t first = 0;
        int top = 0;
    };
    std::vector<WorkFrame> m_workFrames;
    bool m_wasChat = true;
    /// The keyboard is in the panel, and not in another part of the window.
    bool m_hasKeys = false;
    double m_askOthersAt = 0;
    /// Height of what is under the messages, as it was in the frame before.
    float m_bottom = 120;
    bool m_opensRename = false;
    bool m_opensAccount = false;
    std::string m_name;
    /// What has room beside the tabs. The account is 0 wide when it is in the menu.
    struct Top {
        bool hasButtons = true;
        float account = 0;
        float width = 0;
    };
    Top m_top;
    /// The person clicked beside the tabs, and then the panel takes the keyboard.
    bool m_usedTop = false;
    bool m_takesKeys = false;
    ImVec2 m_from;
    ImVec2 m_to;
    int m_seen = -10;
};

/// All of a conversation in Markdown.
std::string ConversationText(const Conversation& tab);

} // namespace next
