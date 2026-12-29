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
    if (call.parameters.empty()) throw std::runtime_error("Give waiting, queue or lines");
    for (const auto& tab : app.chat.Tabs())
        if (IsAsking(tab->Lines().Entries(), call.parameters)) return app.board.Change(app, *tab, call.parameters), Json("ok");
    if (call.seconds < kLongestLook) return std::nullopt;
    throw std::runtime_error("Only a conversation of this window puts something on the board, so that the answer finds it");
}

} // namespace

std::vector<RemoteOperation> BoardOperations() {
    return {
        {"board", "The board that the person looks at. Each list that you give takes the place of your one before; the rest stays. The editor shows the agents by itself, and an answer comes "
                  "as a message of the person: do not wait or look for it. Call it only when something changed. Write in the language of the person.",
         R"({"waiting": {"type": "array", "description": "What only the person decides or does. Leave out what is settled", "items": {"type": "object", "properties": {"id": {"type": "string"}, "text": {"type": "string", "description": "One line"}, "detail": {"type": "string"}, "options": {"type": "array", "items": {"type": "string"}}, "look": {"type": "string", "description": "File or address to look at"}}, "required": ["id", "text"]}},
             "queue": {"type": "array", "items": {"type": "string"}, "description": "What comes next, in order"},
             "lines": {"type": "array", "description": "Such as numbers", "items": {"type": "object", "properties": {"text": {"type": "string"}, "look": {"type": "string", "enum": ["good", "warning", "bad"]}}, "required": ["text"]}}})",
         {}, RemoteEffect::Reads, ChangeBoard},
    };
}

} // namespace next
