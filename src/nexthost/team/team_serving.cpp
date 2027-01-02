#include "nexthost/team/team.h"
#include "nexthost/windows.h"

/// What the page asks of this PC as one that works for the other PCs of its person.
namespace next::team {
namespace {

constexpr HostRoles kForWindows = static_cast<HostRoles>(HostRole::Window);

} // namespace

std::vector<HostOperation> Team::ServeOperations() {
    const auto check = [this](const HostCall&) {
        CheckOrder();
        if (m_state != State::Member) throw std::runtime_error("This PC is in no network");
    };
    const auto done = [](HostBase& host, const std::string& problem) {
        host.Wake(); // also with a problem: what was taken away is told at once
        if (!problem.empty()) throw std::runtime_error(problem);
        return Json::object();
    };
    return {
        Pressed("team.serve", "If another PC of this person may run commands on this one, as the user of Windows that is signed in here. `pc` is the id of one of team.serving, and `agents` is if its agents may too.", R"({"press": {"type": "string"}, "pc": {"type": "string"}, "on": {"type": "boolean"}, "agents": {"type": "boolean"}})", {"press", "pc", "on", "agents"}, check,
            [this, done](HostBase& host, const HostCall& call) {
                const std::string pc = call.Get<std::string>("pc", "");
                if (pc == m_me) throw std::runtime_error("That is this PC");
                return done(host, m_serving.Mark(pc, call.Get<bool>("on", false), call.Get<bool>("agents", false)));
            }),
        Pressed("team.serve-pause", "While it is `on` nothing new of other PCs begins here. What runs goes on.", R"({"press": {"type": "string"}, "on": {"type": "boolean"}})", {"press", "on"}, check,
            [this, done](HostBase& host, const HostCall& call) { return done(host, m_serving.Pause(call.Get<bool>("on", true))); }),
        {"team.serving", "The other PCs of this person in `pcs`, with which of them `mayRun` commands here and if their `agents` may too. `paused` is if nothing new begins.", "{}", {}, RemoteEffect::Reads, kForWindows, [this](HostBase&, HostCall&) -> std::optional<Json> { return m_serving.Board(m_me); }, true},
    };
}

} // namespace next::team
