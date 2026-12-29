#include "agent/board.h"
#include "agent/conversation.h"
#include "app/app.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <stdexcept>

/// What a conversation puts on the board of the person. It is an operation that Reads, so nobody is asked before it: it
/// changes only what the board shows.
namespace next {
namespace {

/// The use of the tool can come after its call.
constexpr double kLongestLook = 5;

bool IsAsking(const std::vector<ChatEntry>& entries, const Json& parameters) {
    return std::ranges::any_of(entries, [&](const ChatEntry& entry) {
        if (entry.kind != ChatEntry::Kind::Tool) return false;
        const ToolUse& tool = entry.tool;
        const bool isAtWork = tool.state != ToolUse::State::Done && tool.state != ToolUse::State::Failed && tool.state != ToolUse::State::Refused;
        // Compared as values: the order of the names is not the same on each way.
        return (isAtWork && tool.name == "mcp__nexteditor__board" && nlohmann::json(tool.input) == nlohmann::json(parameters)) || IsAsking(tool.steps, parameters);
    });
}

std::optional<Json> ChangeBoard(App& app, RemoteCall& call) {
    if (!GetSettings().On("agent.board")) throw std::runtime_error("The person turned the board off. Say it in the conversation");
    if (call.parameters.empty()) throw std::runtime_error("Give work, waiting, queue or lines");
    for (const auto& tab : app.chat.Tabs())
        if (IsAsking(tab->Lines().Entries(), call.parameters)) {
            const std::string note = app.board.Change(app, *tab, call.parameters);
            return Json(note.empty() ? "ok" : "ok. " + note);
        }
    if (call.seconds < kLongestLook) return std::nullopt;
    throw std::runtime_error("Only a conversation of this window puts something on the board, so that the answer finds it");
}

} // namespace

std::vector<RemoteOperation> BoardOperations() {
    return {
        {"board", "The board that the person looks at. Fill work first. A list that you give replaces your last one; the rest stays. Work with an agent goes away when that ends. "
                  "An answer comes as a message of the person: do not wait or look for it. Call it only when something changed, in the language of the person.",
         R"({"work": {"type": "array", "description": "What goes on now", "items": {"type": "object", "properties": {"title": {"type": "string", "description": "What it is, no technical name"}, "text": {"type": "string", "description": "What it does now, one line"}, "agent": {"type": "string", "description": "Name of its agent, or description of its command"}}, "required": ["title", "text"]}},
             "waiting": {"type": "array", "description": "What only the person decides or does. Leave out what is settled", "items": {"type": "object", "properties": {"id": {"type": "string"}, "text": {"type": "string", "description": "One line"}, "detail": {"type": "string"}, "options": {"type": "array", "items": {"type": "string"}}, "look": {"type": "string", "description": "File or address to look at"}}, "required": ["id", "text"]}},
             "queue": {"type": "array", "items": {"type": "string"}, "description": "What comes next, in order"},
             "lines": {"type": "array", "description": "Such as numbers", "items": {"type": "object", "properties": {"text": {"type": "string"}, "look": {"type": "string", "enum": ["good", "warning", "bad"]}}, "required": ["text"]}}})",
         {}, RemoteEffect::Reads, ChangeBoard},
    };
}

} // namespace next
