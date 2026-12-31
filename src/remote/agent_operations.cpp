#include "agent/own_agents.h"
#include "app/app.h"
#include "remote/operations.h"

/// Agents that the editor runs, for the models that have none or whose own it cannot see. See docs/specs/own-agents.md.
namespace next {
namespace {

std::optional<Json> StartAgent(App& app, RemoteCall& call) {
    Conversation& parent = OwnAgents::ParentOf(app, call.conversation);
    return OwnAgents::Start(app, parent, {call.Get<std::string>("name", ""), call.Get<std::string>("task", ""), call.Get<std::string>("model", ""), call.Get("read_only", false)});
}

std::optional<Json> TellStatus(App& app, RemoteCall& call) { return OwnAgents::Status(app, OwnAgents::ParentOf(app, call.conversation), call.Get<std::string>("id", "")); }

std::optional<Json> SendToAgent(App& app, RemoteCall& call) {
    return OwnAgents::Tell(app, OwnAgents::ParentOf(app, call.conversation), call.Get<std::string>("id", ""), call.Get<std::string>("text", ""));
}

std::optional<Json> StopAgent(App& app, RemoteCall& call) {
    const std::string id = call.Get<std::string>("id", "");
    if (id.empty()) throw std::runtime_error("Say the id of the agent, or \"all\"");
    return OwnAgents::Stop(app, OwnAgents::ParentOf(app, call.conversation), id == "all" ? "" : id);
}

} // namespace

std::vector<RemoteOperation> AgentOperations() {
    // They change only conversations of the one that asks, so they are no reason to ask the person each time. What the agent does is asked as ever.
    return {
        {"agent_start", "Starts an agent that works beside you in the same folder, and answers at once. It knows nothing of this conversation. Its report comes to you as a message.",
         R"({"name": {"type": "string", "description": "2 to 5 words"},
             "task": {"type": "string", "description": "All that it needs: goal, files, what is decided, what to report"},
             "read_only": {"type": "boolean"},
             "model": {"type": "string", "description": "Only when the person asked for another one"}})",
         {"name", "task"}, RemoteEffect::Reads, StartAgent},
        {"agent_status", "Your agents and their states. With an id also its whole report, which then does not come as a message.", R"({"id": {"type": "string"}})", {}, RemoteEffect::Reads, TellStatus},
        {"agent_message", "Says something to one of your agents. One that is done goes on with it, and still knows its work.", R"({"id": {"type": "string"}, "text": {"type": "string"}})", {"id", "text"}, RemoteEffect::Reads, SendToAgent},
        {"agent_stop", "Stops one of your agents.", R"({"id": {"type": "string", "description": "Or \"all\""}})", {"id"}, RemoteEffect::Reads, StopAgent},
    };
}

} // namespace next
