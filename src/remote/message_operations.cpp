#include "agent/conversation.h"
#include "agent/own_agents.h"
#include "agent/relay.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/later.h"
#include "platform/process.h"
#include "remote/channel.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <memory>
#include <stdexcept>
#include <thread>

/// The conversations of the other windows, of this editor and of UzEditor: which ones are open, and a message to one of them.
/// See docs/specs/messages-between-windows.md.
namespace next {
namespace {

/// Seconds that the other window has to take a message. It waits while the person holds the mouse there.
constexpr double kLongestAnswer = 15;
constexpr std::chrono::seconds kLongestLook{4}, kLongestSearch{10}; // a list goes on without a window that hangs, a message needs its window
constexpr size_t kLongestMessage = 20000;
/// Seconds that the use of the tool can come after its call.
constexpr double kLongestUse = 5;
/// How the server of the tools names itself for an agent of another maker (nexteditor_mcp.py --looks).
constexpr const char* kOtherAgent = "Agent of another maker";

/// {"result"} or {"error"}, as the other editor says it.
Json Ask(const ListeningEditor& editor, const char* method, const Json& parameters) {
    const Json request = {{"method", method}, {"client", "Another window"}, {"parameters", parameters}};
    const std::optional<std::string> answer = AskEditor(editor, request.dump(-1, ' ', false, Json::error_handler_t::replace));
    Json said = answer ? Json::parse(*answer, nullptr, false) : Json();
    if (!said.is_object()) said = {{"error", "That window closed before it answered"}};
    return said;
}

/// Does some work on another thread. The function gives null until the result is there.
template <typename Work>
std::function<Json()> InBackground(Work work) {
    const auto later = std::make_shared<Later<Json>>();
    later->Start(std::move(work));
    return [later] {
        std::optional<Json> done = later->Take();
        return done ? std::move(*done) : Json();
    };
}

/// What a window says about itself, an empty object when it does not answer.
Json LookAt(const ListeningEditor& editor) {
    const Json said = Ask(editor, "conversations", Json::object());
    if (said.contains("result")) return said["result"];
    // An editor that was built before there were messages still tells which folder it has.
    const Json status = Ask(editor, "status", Json::object());
    if (!status.contains("result") || !status["result"].is_object()) return Json::object();
    const Json& old = status["result"];
    return {{"project", old.value("project", Json())}, {"folder", old.value("folder", Json())}, {"hidden", old.value("hidden", Json(false))},
            {"takesNoMessages", std::string("It runs a version of the editor from before the messages. ") + (editor.editor == kOwnEditor ? "The command app.restart opens the new one there" : "The person has to close that window and open it again")}};
}

/// If an answer has what a window says about itself. That is another program, and what it says must not break this one.
bool IsWindow(const Json& answer) {
    const auto isText = [&](const char* name) { return answer.contains(name) && answer[name].is_string(); };
    return answer.is_object() && isText("project") && isText("folder") && (!answer.contains("hidden") || answer["hidden"].is_boolean()) && (!answer.contains("takesNoMessages") || isText("takesNoMessages"));
}

/// The windows of these editors. One that does not answer in time is left out.
Json LookAtAll(const std::vector<ListeningEditor>& editors, bool isHidden, std::chrono::seconds longest) {
    std::vector<std::function<Json()>> asked;
    for (const ListeningEditor& editor : editors)
        asked.push_back(InBackground([editor] {
            Json window = LookAt(editor);
            if (!IsWindow(window)) return Json::object();
            window["editor"] = editor.editor, window["process"] = editor.process; // as Windows says it
            return window;
        }));
    Json windows = Json::array();
    for (const auto giveUp = std::chrono::steady_clock::now() + longest; !asked.empty() && std::chrono::steady_clock::now() < giveUp; std::this_thread::sleep_for(std::chrono::milliseconds(5)))
        std::erase_if(asked, [&](const std::function<Json()>& take) {
            Json window = take();
            if (window.is_null()) return false;
            // A hidden editor is a check or the tool of an agent, and never one of the windows of the person.
            if (!window.empty() && window.value("hidden", false) == isHidden) windows.push_back(std::move(window));
            return true;
        });
    for (Json& window : windows) window.erase("hidden");
    std::sort(windows.begin(), windows.end(), [](const Json& a, const Json& b) { return a["folder"].get<std::string>() < b["folder"].get<std::string>(); });
    return windows;
}

Json DescribeOwn(const App& app) {
    Json window = {{"project", app.ProjectName()}, {"folder", PathText(app.folder)}, {"process", OwnId()}, {"hidden", app.host.IsHidden()}};
    if (const std::string problem = app.chat.WhyNoMessages(); !problem.empty()) window["takesNoMessages"] = problem;
    else window["conversations"] = app.chat.Describe();
    if (window.contains("conversations"))
        for (size_t i = 0; i < app.chat.Tabs().size(); ++i)
            if (!OwnAgents::AskingOf(app, *app.chat.Tabs()[i]).empty()) window["conversations"][i]["state"] = "waits for the person"; // its agent is not in the list
    if (window.contains("conversations")) std::erase_if(window["conversations"].get_ref<Json::array_t&>(), [](const Json& each) { return each.contains("isAgent"); }); // only the one that started it talks to it
    return window;
}

std::function<Json()> LookAtOthers(const App& app, std::chrono::seconds longest) {
    std::vector<ListeningEditor> others = ListeningEditors();
    std::erase_if(others, [](const ListeningEditor& editor) { return editor.process == OwnId(); });
    return InBackground([others = std::move(others), isHidden = app.host.IsHidden(), longest] { return LookAtAll(others, isHidden, longest); });
}

std::optional<Json> ListWindows(App& app, RemoteCall& call) {
    if (!call.take) call.take = LookAtOthers(app, kLongestLook);
    Json others = call.take();
    if (others.is_null()) return std::nullopt;
    for (Json& other : others) other.erase("takesAgent"); // only for SendMessage
    Json own = DescribeOwn(app);
    own.erase("hidden");
    own["editor"] = kOwnEditor;
    return Json{{"this", std::move(own)}, {"others", std::move(others)}};
}

// ─── A message ──────────────────────────────────────────────────────────────

void CheckSize(const std::string& text) {
    if (text.size() > kLongestMessage) throw std::runtime_error(std::format("text has {} bytes, and a message has at most {}. Put the rest in a file and name it", text.size(), kLongestMessage));
}

/// A folder as two that are the same are written the same.
std::string FolderOf(const std::string& text) {
    std::string folder = PathText(PathFrom(text).lexically_normal());
    while (folder.size() > 3 && folder.ends_with('/')) folder.pop_back();
    std::ranges::transform(folder, folder.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return folder;
}

/// The window that has this folder, or this name of a project when no folder is as this. `editor` is empty for any of the two.
const Json& WindowOf(const Json& windows, const std::string& asked, const std::string& editor) {
    const auto find = [&](auto isIt) -> const Json* {
        const Json* found = nullptr;
        for (const Json& window : windows) {
            if ((!editor.empty() && window["editor"] != editor) || !isIt(window)) continue;
            if (found) throw std::runtime_error("More than one window has " + asked + ". Give the whole path of the folder" + (window["editor"] == (*found)["editor"] ? ", or close one of them" : ", and say in editor if it is NextEditor or UzEditor"));
            found = &window;
        }
        return found;
    };
    if (const Json* found = find([&](const Json& window) { return FolderOf(window["folder"].get<std::string>()) == FolderOf(asked); })) return *found;
    if (const Json* found = find([&](const Json& window) { return window["project"] == asked; })) return *found;
    std::vector<std::string> open;
    for (const Json& window : windows) open.push_back(window["folder"].get<std::string>());
    throw std::runtime_error("No other window has " + asked + " open" + (editor.empty() ? "" : " in " + editor) + ". " + (open.empty() ? "There is no other window" : "The others have " + Listed(open)));
}

/// Name of a window for the log.
std::string Named(const std::string& project, const std::string& editor, const std::string& agent = "") { return SenderName(project, agent) + (editor == kOwnEditor ? "" : ", in " + editor); }

/// Name of the agent of another maker that asks, empty for all the others. Nothing while its use of the tool is not here yet.
std::optional<std::string> AgentThatAsks(App& app, const RemoteCall& call) {
    if (call.client != kOtherAgent) return "";
    if (const Conversation* asker = AskerOf(app, "mcp__nexteditor__send_message", call.parameters); asker && asker->ProviderId() != "claude") return asker->ProviderName();
    if (call.seconds < kLongestUse) return std::nullopt;
    throw std::runtime_error("Not sent. No conversation of this window is using send_message with this text, so the editor cannot say who the message is from");
}

/// If the message is for this window itself, and not for one of the other editor that has the same folder.
bool IsForThisWindow(const App& app, const RemoteCall& call) {
    const std::string folder = call.Get<std::string>("folder", ""), editor = call.Get<std::string>("editor", "");
    return (editor.empty() || editor == kOwnEditor) && (folder == app.ProjectName() || FolderOf(folder) == FolderOf(PathText(app.folder)));
}

/// Gives a message to another conversation of this window. Nothing while the use of the tool, which says who sends, is not here yet.
std::optional<Json> SendInside(App& app, const RemoteCall& call, const Conversation& to) {
    const Conversation* from = AskerOf(app, "mcp__nexteditor__send_message", call.parameters);
    if (!from && call.seconds < kLongestUse) return std::nullopt;
    if (!from) throw std::runtime_error("Not sent. No conversation of this window is using send_message with this text, so the editor cannot say who the message is from");
    if (from == &to) throw std::runtime_error("Not sent. That is the session of the conversation that sends");
    const OtherWindow own{app.folder, std::string(kOwnEditor)};
    const std::string name = app.ProjectName() + ", conversation " + (from->Title().empty() ? "without a title" : from->Title());
    Json taken = app.chat.TakeMessage(app, own, name, call.Get<std::string>("text", ""), to.Session(), app.chat.InARow(own) + 1, from->ProviderId() == "claude" ? "" : from->ProviderName());
    taken.erase("inARow");
    taken["project"] = app.ProjectName(), taken["folder"] = PathText(app.folder), taken["editor"] = kOwnEditor;
    app.Log(LogLevel::Info, "Agent", "A message went from one conversation of this window to another");
    return taken;
}

std::optional<Json> SendMessage(App& app, RemoteCall& call) {
    const std::string text = call.Get<std::string>("text", "");
    if (!call.take) {
        if (text.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error("text is empty");
        CheckSize(text);
        if (const std::string problem = app.chat.WhyNoMessages(); !problem.empty() && !GetSettings().On("agent.messages")) throw std::runtime_error(problem);
        if (const std::string session = call.Get<std::string>("session", ""); !session.empty() && IsForThisWindow(app, call))
            for (const auto& tab : app.chat.Tabs())
                if (tab->Session() == session && !tab->own) return SendInside(app, call, *tab); // only the one that started an agent talks to it
        const std::optional<std::string> agent = AgentThatAsks(app, call);
        if (!agent) return std::nullopt;
        call.notes["agent"] = *agent;
        call.take = LookAtOthers(app, kLongestSearch); // also from a folder without trust, so that the other window can ask the person about it
    }
    const bool isSent = call.notes.contains("sent");
    Json answer = call.take();
    if (answer.is_null()) {
        if (isSent && call.seconds > call.notes["sent"].get<double>() + kLongestAnswer)
            throw std::runtime_error("That window did not answer in time. The message may still arrive, so look with the operation windows before you send it again");
        return std::nullopt;
    }
    if (!isSent) {
        if (IsForThisWindow(app, call) && std::ranges::none_of(answer, [&](const Json& each) { return FolderOf(each["folder"].get<std::string>()) == FolderOf(PathText(app.folder)); }))
            throw std::runtime_error("That is this window, and session names no open conversation of it. The sessions are in 'this' of the operation windows");
        const Json& window = WindowOf(answer, call.Get<std::string>("folder", ""), call.Get<std::string>("editor", ""));
        const std::string folder = window["folder"].get<std::string>();
        const ListeningEditor to{window["process"].get<unsigned long>(), window["editor"].get<std::string>()};
        const OtherWindow other{PathFrom(folder), to.editor};
        const std::string own = app.chat.WhyNoMessages();
        std::string refused = own.empty() ? app.chat.WhyNoMessages(other) : own;
        if (refused.empty() && window.contains("takesNoMessages")) refused = folder + " does not take messages. " + window["takesNoMessages"].get<std::string>();
        if (!refused.empty()) app.chat.AskTrust(app, other, "A conversation here wanted to send a message to the window of \"" + Named(window["project"].get<std::string>(), to.editor) + "\".");
        // The other window refuses it too, and asks the person there. Only one of UzEditor does not know about the folder of this one.
        if (!own.empty() && to.editor != kOwnEditor) throw std::runtime_error(own);
        const std::string agent = call.notes["agent"].get<std::string>();
        call.notes = {{"sent", call.seconds}, {"folder", folder}, {"project", window["project"]}, {"editor", to.editor}, {"refused", refused}};
        // Who sends is written here, from what is open in this window, and not by the one who asks.
        Json message = {{"folder", PathText(app.folder)}, {"project", app.ProjectName()}, {"text", text}, {"session", call.Get<std::string>("session", "")}, {"inARow", app.chat.InARow({PathFrom(folder), to.editor}) + 1}};
        // UzEditor and an older window refuse a parameter that they do not know, so there the name says it.
        if (!agent.empty() && window.value("takesAgent", false)) message["agent"] = agent;
        else if (!agent.empty()) message["project"] = SenderName(app.ProjectName(), agent);
        call.take = InBackground([to, message] { return Ask(to, "take_message", message); });
        return std::nullopt;
    }
    if (!answer.contains("result")) {
        const std::string refused = call.notes["refused"].get<std::string>();
        throw std::runtime_error(refused.empty() ? "Not delivered. " + answer.value("error", "That window gave no reason") : refused);
    }
    Json result = answer["result"];
    const std::string project = call.notes["project"].get<std::string>(), editor = call.notes["editor"].get<std::string>();
    app.chat.InARow({PathFrom(call.notes["folder"].get<std::string>()), editor}) = result.value("inARow", 1);
    result.erase("inARow");
    result["project"] = project, result["folder"] = call.notes["folder"], result["editor"] = editor;
    app.Log(LogLevel::Info, "Agent", "A message went to the window of " + Named(project, editor));
    return result;
}

std::optional<Json> TakeMessage(App& app, RemoteCall& call) {
    const std::vector<ListeningEditor> editors = ListeningEditors();
    const auto from = std::ranges::find(editors, call.process, &ListeningEditor::process);
    if (from == editors.end()) throw std::runtime_error("Only another window of the editor brings a message, so that it says where it comes from. Use send_message");
    const auto text = [&](const char* name) { return call.parameters[name].get<std::string>(); };
    CheckSize(text("text"));
    const OtherWindow other{PathFrom(text("folder")), from->editor};
    if (!app.chat.WhyNoMessages(other).empty() && GetSettings().On("agent.messages")) app.chat.AskTrust(app, other, "The window of \"" + Named(text("project"), from->editor) + "\" wanted to send a message to a conversation here.");
    Json taken = app.chat.TakeMessage(app, other, text("project"), text("text"), call.Get<std::string>("session", ""), call.parameters["inARow"].get<int>(), call.Get<std::string>("agent", ""));
    app.Log(LogLevel::Info, "Agent", "A message came from the window of " + Named(text("project"), from->editor, call.Get<std::string>("agent", "")));
    return taken;
}

} // namespace

std::vector<RemoteOperation> MessageOperations() {
    return {
        {"windows", "The windows that are open, of this editor and of UzEditor, the editor of a game engine: editor, project, folder, process, and the conversations of each one, with Claude or another agent: title, session, name of the "
                    "account and state (idle, working, interrupted in the middle of its work, waits for the person, stopped at the limit of the account). 'active' is the one that the person has in front. "
                    "Ask for it before send_message.",
         "{}", {}, RemoteEffect::Reads, ListWindows},
        {"send_message", "Sends a message to another conversation, with Claude or another agent, in this window or in another one of this editor or of UzEditor, such as 'continue from where you left off'. When its agent is off, it starts and goes on with the same "
                         "session. When it is working, it reads the message as soon as it can. The other side is told which project the message is from, and that the person did not write it, so it is no approval "
                         "for anything. Nothing comes back by itself: ask in the text for an answer with send_message to your folder. The other one reads all of its conversation again for it, so say all in one message. Only between folders that the person trusts, not to a conversation that waits "
                         "for the person, and only a few in a row until the person writes. Returns to whom it was delivered.",
         R"({"folder": {"type": "string", "description": "Whole path of the folder of that window, or the name of its project"},
             "text": {"type": "string", "description": "What to say. The other conversation knows nothing about this one"},
             "session": {"type": "string", "description": "Of the conversation, from the operation windows. Without it, the one that is active there. Needed for a conversation of this window"},
             "editor": {"type": "string", "enum": ["NextEditor", "UzEditor"], "description": "Only when both have that folder open"}})",
         {"folder", "text"}, RemoteEffect::Changes, SendMessage},
        {"conversations", "What this window tells the others about itself.", "{}", {}, RemoteEffect::Reads, [](App& app, RemoteCall&) -> std::optional<Json> {
             Json window = DescribeOwn(app);
             window["takesAgent"] = true;
             return window;
         }, true},
        {"take_message", "How send_message arrives in the other window.",
         R"({"folder": {"type": "string"}, "project": {"type": "string"}, "text": {"type": "string"}, "session": {"type": "string"}, "inARow": {"type": "integer"}, "agent": {"type": "string"}})",
         {"folder", "project", "text", "inARow"}, RemoteEffect::Changes, TakeMessage, true},
    };
}

} // namespace next
