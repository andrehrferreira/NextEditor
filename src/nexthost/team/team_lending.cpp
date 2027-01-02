#include "nexthost/team/team.h"
#include "nexthost/windows.h"

/// What the page asks of the graphics card that this PC lends, and of those that others lend to it.
namespace next::team {
namespace {

constexpr HostRoles kForWindows = static_cast<HostRoles>(HostRole::Window);
/// In seconds: what another PC said of its history counts as new for so long, and it has so long to say it.
constexpr double kUsesNew = 2, kUsesWait = 10;

Json Done(HostBase& host, const std::string& problem) {
    if (!problem.empty()) throw std::runtime_error(problem);
    host.Wake();
    return Json::object();
}

} // namespace

std::vector<HostOperation> Team::LendOperations() {
    const auto check = [this](const HostCall&) {
        CheckOrder();
        if (m_state != State::Member) throw std::runtime_error("This PC is in no network");
    };
    return {
        Pressed("team.lend", "Lends the 3D script of this PC to a person of the team: so many minutes of the graphics card for a `day` and for a `week`, with all their PCs together. With `kind`, such as openai:image, a service with a key: so many things, tokens or decisions. The key stays here. 0 for both takes it away.", R"({"press": {"type": "string"}, "person": {"type": "string"}, "kind": {"type": "string"}, "day": {"type": "number"}, "week": {"type": "number"}})", {"press", "person", "day", "week"}, check,
            [this](HostBase& host, const HostCall& call) { return Done(host, m_lender.Lend(call.Get<std::string>("person", ""), call.Get<std::string>("kind", lend::kScript), {call.Get<double>("day", 0), call.Get<double>("week", 0)})); }),
        Pressed("team.lend-away", "If what is lent begins only after 10 minutes without mouse and keyboard.", R"({"press": {"type": "string"}, "on": {"type": "boolean"}})", {"press", "on"}, check,
            [this](HostBase& host, const HostCall& call) { return Done(host, m_lender.SetOnlyAway(call.Get<bool>("on", true))); }),
        Pressed("team.lend-stop", "Ends what the graphics card makes for somebody else, or takes it out of the queue.", R"({"press": {"type": "string"}, "id": {"type": "string"}})", {"press", "id"}, check,
            [this](HostBase& host, const HostCall& call) { return Done(host, m_lender.Stop(call.Get<std::string>("id", ""))); }),
        Pressed("team.lend-cancel", "Gives up what this PC asked others of the team for. `id` is that of `asked` in team.lending.", R"({"press": {"type": "string"}, "id": {"type": "string"}})", {"press", "id"}, check,
            [this](HostBase& host, const HostCall& call) { return Done(host, m_borrower.Cancel(call.Get<std::string>("id", ""))); }),
        {"team.lending", "`mine` is what this PC lends: to whom, how much of it they used, and what is there now. `others` is what others lend to this person, with the minutes used and the limit of a `day` and a `week`. `services` is the same for their services with a key, counted in `unit`. `asked` is what this PC waits for.", "{}", {}, RemoteEffect::Reads, kForWindows, [this](HostBase&, HostCall&) -> std::optional<Json> { return Json{{"mine", m_lender.Board()}, {"others", m_borrower.Others()}, {"services", m_borrower.Services()}, {"asked", m_borrower.AskedNow()}}; }, true},
        {"team.lend-uses", "The newest 200 `lines` of what this PC lent, and the `sums` in minutes of each person for this day, week and month. With `pc`, an id of `others`: what this person used of that PC, without sums. `services` has the same of the services with a key.", R"({"pc": {"type": "string"}})", {}, RemoteEffect::Reads, kForWindows,
            [this](HostBase&, HostCall& call) -> std::optional<Json> {
                if (!call.Has("pc")) return m_lender.History();
                const std::string pc = call.Get<std::string>("pc", "");
                const bool isFirst = !call.notes.contains("since");
                if (isFirst) call.notes["since"] = SteadySeconds() - kUsesNew;
                if (std::optional<Json> uses = m_borrower.UsesSince(pc, call.notes["since"])) return uses;
                if (isFirst) m_borrower.AskUses(pc);
                if (call.seconds > kUsesWait) throw std::runtime_error("That PC did not answer");
                return std::nullopt;
            },
            true},
    };
}

} // namespace next::team
