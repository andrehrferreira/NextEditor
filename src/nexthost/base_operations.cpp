#include "nexthost/places.h"
#include "nexthost/server.h"

/// The operations that the host has without any part: who is here, what they do and what happened.
namespace next {

std::vector<HostOperation> HostServer::Operations() {
    constexpr auto kWindow = static_cast<HostRoles>(HostRole::Window);
    return {
        {"hello", "A program of the editor says that it is here.",
         R"({"build": {"type": "string"}, "protocol": {"type": "integer"}, "folder": {"type": "string"}, "project": {"type": "string"}})", {}, RemoteEffect::Reads, kPersonRoles | HostRole::Voice,
         [this](HostBase&, HostCall& call) -> std::optional<Json> {
             m_windows.Hello(call.process, call.role, call.parameters);
             m_hasChanged = true;
             return Json{{"protocol", nexthost::kProtocol}, {"build", m_build}, {"isOlder", m_build < call.Get<std::string>("build", "")}};
         }, true},
        {"report", "All that a window does now.",
         R"({"folder": {"type": "string"}, "project": {"type": "string"}, "process": {"type": "integer"}, "inFront": {"type": "boolean"}, "conversations": {"type": "array"}, "accounts": {"type": "array"}})", {}, RemoteEffect::Reads, kWindow,
         [this](HostBase&, HostCall& call) -> std::optional<Json> {
             m_windows.Report(call.process, call.parameters);
             m_hasChanged = true;
             return Json::object();
         }, true},
        {"bye", "A window closes.", R"({"why": {"type": "string"}})", {}, RemoteEffect::Reads, kWindow,
         [this](HostBase&, HostCall& call) -> std::optional<Json> {
             m_windows.Bye(call.process, call.Get<std::string>("why", "closed"));
             return Json::object();
         }, true},
        {"replace", "A window has a newer build in its place in host/, and starts it when this one ended.", "{}", {}, RemoteEffect::Reads, kWindow,
         [this](HostBase&, HostCall&) -> std::optional<Json> {
             if (!m_leavesSince) m_leavesSince = SteadySeconds(), Log(LogLevel::Info, "Host", "Gives its place to a newer build");
             return Json::object();
         }, true},
        {"windows", "The windows of the editor that are open: project, folder, and for each conversation its state, model, account, tokens, the agents that work in it and the question that waits for the person.", "{}", {}, RemoteEffect::Reads, kAllRoles,
         [this](HostBase&, HostCall&) -> std::optional<Json> {
             Json windows = Json::array();
             for (const HostWindow& window : m_windows.All()) windows.push_back(window.report);
             return Json{{"windows", std::move(windows)}};
         }},
        {"events", "What happened after the event with this number. Waits when there is nothing.", R"({"after": {"type": "integer"}, "seconds": {"type": "number"}})", {}, RemoteEffect::Reads,
         kPersonRoles | HostRole::Voice | HostRole::Assistant, [this](HostBase&, HostCall& call) { return Events(call); }, true},
        {"status", "How the host is.", "{}", {}, RemoteEffect::Reads, kAllRoles, [this](HostBase&, HostCall&) -> std::optional<Json> { return Status(); }, true},
        {"describe", "The operations that who asks may use as tools.", "{}", {}, RemoteEffect::Reads, kAllRoles,
         [this](HostBase&, HostCall& call) -> std::optional<Json> {
             Json list = Json::array();
             for (const HostOperation& each : m_operations)
                 if (!each.isInternal && Has(each.roles, call.role)) list.push_back(DescribeOperation(each.name, each.help, each.parameters, each.required, each.effect == RemoteEffect::Reads));
             return list;
         }, true},
    };
}

} // namespace next
