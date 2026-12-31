#include "agent/board.h"
#include "agent/conversation.h"
#include "app/app.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <stdexcept>

/// What a model says about its own work: what is open, what is done and why it rests. It Reads, as the board. See docs/specs/work.md.
namespace next {
namespace {

/// The use of the tool can come after its call.
constexpr double kLongestLook = 5;

/// Its own use of the tool, and not one of an agent in it.
bool AsksItself(const Conversation& chat, const Json& parameters) {
    const nlohmann::json asked = parameters;
    return std::ranges::any_of(chat.Lines().Entries(), [&](const ChatEntry& entry) { return entry.kind == ChatEntry::Kind::Tool && entry.tool.name == kWorkTool && nlohmann::json(entry.tool.input) == asked; });
}

std::optional<Json> TakeWork(App& app, RemoteCall& call) {
    Conversation* asker = AskerOf(app, kWorkTool, call.parameters);
    if (!asker && call.seconds < kLongestLook) return std::nullopt;
    if (!asker) throw std::runtime_error("Only a conversation of this window says this, with its own tool and not with a script");
    if (asker->own || !AsksItself(*asker, call.parameters)) throw std::runtime_error("An agent keeps no list here. Say in your report what is open");
    return Json(asker->TakeWorkSaid(app, call.parameters));
}

} // namespace

std::vector<RemoteOperation> WorkOperations() {
    return {
        {"work", "Says why you rest, before you end a turn of work. A text alone does not end it: the editor tells you to go on.",
         R"({"open": {"type": "array", "items": {"type": "string"}, "description": "Steps to add that are still to do"},
             "done": {"type": "array", "items": {"type": "string"}, "description": "Steps of these that are done"},
             "rest": {"type": "string", "enum": ["done", "person", "own"], "description": "All is done, only the person can decide, or something of yours still runs"},
             "question": {"type": "string", "description": "For person, one line. For own: what runs"},
             "options": {"type": "array", "items": {"type": "string"}, "description": "Ready answers"},
             "look": {"type": "string", "description": "Picture or file to look at"}})",
         {}, RemoteEffect::Reads, TakeWork},
    };
}

} // namespace next
