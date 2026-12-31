#pragma once
#include "agent/mentions.h"
#include "agent/pictures.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct ImGuiInputTextCallbackData;

namespace next {

class App;
class Assistant;

/// What the panel does by itself. The other commands go to Claude Code as they were written.
enum class ChatCommand {
    None,
    AttachFile,
    AttachFolder,
    Mention,
    Clear,
    History,
    Rewind,
    Fork,
    Rename,
    Copy,
    Export,
    Aside,
    Model,
    Effort,
    Mode,
    Accounts,
    Servers,
    Context,
    FocusView,
    Settings,
};

/// The box where a message is written: files and pictures, "/" and "@", the model, the mode and the queue.
class Composer {
public:
    struct Asked {
        ChatCommand command = ChatCommand::None;
        std::string text;
    };
    /// Draws it at the cursor. Returns what the person asked besides sending a message.
    Asked Draw(App& app, Assistant& assistant, PictureShelf& pictures, float width);
    /// Files that were dropped on the panel.
    void Attach(App& app, Assistant& assistant, const std::vector<std::filesystem::path>& files);
    /// Puts "/" or "@" in the message, which opens its list.
    void OpenList(Assistant& assistant, const char* start);
    /// Puts the keyboard in the field at the next frame.
    void Focus() { m_wantsFocus = true; }
    bool HasList() const { return m_hasList; }
    /// Opens the menu of the model or of the mode in the next frame.
    void OpenModel() { m_opensModel = true; }
    void OpenMode() { m_opensMode = true; }
    /// Names in the list, for the checks.
    std::string State() const;

private:
    struct Item {
        const char* icon = "";
        std::string name;
        std::string detail;
        /// Title over the first one of a group.
        std::string group;
        ChatCommand command = ChatCommand::None;
        /// Words that take the place of what was written.
        std::string text;
        std::optional<Attachment> attachment;
    };
    struct Edit {
        int from = 0;
        int to = 0;
        std::string text;
    };
    static int Callback(ImGuiInputTextCallbackData* data);

    Asked Send(App& app, Assistant& assistant);
    /// The word under the cursor when it begins with "/" or "@".
    std::string_view WordAtCursor(const std::string& text) const;
    void FillList(App& app, Assistant& assistant);
    std::vector<Item> SlashItems(const Assistant& assistant, std::string_view query) const;
    Asked Choose(Assistant& assistant, const Item& item);
    Asked DrawList(Assistant& assistant, float left, float bottom, float width);
    Asked DrawField(App& app, Assistant& assistant, float width);
    Asked DrawFooter(App& app, Assistant& assistant, float width);
    void DrawModelMenu(App& app, Assistant& assistant);
    void DrawModeMenu(Assistant& assistant);
    void DrawContext(Assistant& assistant, Asked& asked);
    void HandlePaste(App& app, Assistant& assistant);
    /// Puts a pasted picture in the conversation where it was pasted, once it is read.
    void TakePasted(App& app, Assistant& assistant);
    void Change(std::string& text, Edit edit);

    MentionFiles m_files;
    std::vector<Item> m_items;
    /// The name of a model of OpenRouter that the person types.
    std::string m_otherModel;
    /// And of one of the router.
    std::string m_routerModel;
    /// The search that the list answers, to make it again only when it changes.
    std::string m_query;
    size_t m_known = 0;
    size_t m_marked = 0;
    bool m_hasList = false;
    bool m_isRefused = false;
    bool m_scrolls = false;
    bool m_opensModel = false;
    bool m_opensMode = false;
    int m_cursor = 0;
    std::optional<Edit> m_edit;
    bool m_isActive = false;
    /// The field, and the text that it had, to see when somebody else changed it.
    unsigned m_field = 0;
    std::string m_text;
    /// Something else wrote in the message while the person was not there, and they go on after it.
    bool m_goesToEnd = false;
    bool m_wantsFocus = false;
    bool m_dropsTab = false;
    Later<std::vector<std::filesystem::path>> m_picked;
    Later<std::filesystem::path> m_pickedFolder;
    /// A picture of the clipboard that is being read, and the tab of its conversation.
    Later<std::optional<Attachment>> m_pasted;
    std::string m_pastedIn;
    double m_pasteGivesUp = 0;
    /// The person sent the message meanwhile, so it goes with the picture.
    bool m_sendsPasted = false;
};

} // namespace next
