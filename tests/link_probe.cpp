// Runs the links of the other agents without a window, for test_links.py. Answers with one JSON line on stdout.
//   link_probe never <id> [name] [description]   {never}
//   link_probe find <command>      {custom, codex}: the programs that would run, seen from the current folder
//   link_probe run <program>       talks to an agent, as the JSON of stdin says: provider, arguments, mode, model, canBypass, account, session, hasLines, answer, seconds, and
//                                  steps, each {"say"}, {"mode"} or {"stop"}: words of an event to wait for before it stops the turn, or none to do it at once.
//                                  Without an answer the questions stay open. Gives {problem, runs, mode, modes, models, told, session, needs, events}
#include "agent/acp_link.h"
#include "agent/codex_link.h"
#include "platform/crash_report.h"
#include <chrono>
#include <iostream>
#include <iterator>
#include <thread>

using namespace next;

void next::WriteLog(std::string_view, std::string_view, std::string_view) {}

namespace {

Json RunAgent(const char* program, const Json& wanted) {
    const std::unique_ptr<AgentLink> link = MakeAgentLink(TextOf(wanted, "provider") == "codex" ? AgentProtocol::Codex : AgentProtocol::Acp);
    LinkStart start;
    start.providerId = TextOf(wanted, "provider");
    start.program = program;
    for (const ProviderSpec& spec : KnownProviders())
        if (spec.id == start.providerId) start.envHomeVar = spec.envHomeVar;
    start.account = TextOf(wanted, "account");
    start.folder = std::filesystem::current_path();
    start.server = program; // any file that is there, for an agent only hears of it
    start.mode = TextOf(wanted, "mode"), start.model = TextOf(wanted, "model");
    start.canBypass = FlagOf(wanted, "canBypass");
    start.session = TextOf(wanted, "session"), start.goesOn = !start.session.empty(), start.hasLines = FlagOf(wanted, "hasLines");
    for (const Json& each : PartOf(wanted, "arguments")) start.args.push_back(each.get<std::string>());

    Json seen = {{"modes", Json::array()}, {"models", Json::array()}, {"events", Json::array()}, {"needs", Json::object()}, {"session", ""}, {"told", ""}};
    seen["problem"] = link->Start(start, [&](const std::string& id) { seen["session"] = id; }, [&](const std::vector<ProviderModelInfo>& models, const std::vector<ProviderModeInfo>& modes, const std::string&, const std::string& mode) {
        for (const ProviderModeInfo& each : modes) seen["modes"].push_back(each.id);
        for (const ProviderModelInfo& each : models) seen["models"].push_back(each.id);
        seen["told"] = mode;
    });
    const Json& steps = PartOf(wanted, "steps");
    size_t next = 0;
    bool isAnswering = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(wanted.value("seconds", 15)); // a true model needs more
    while (link->IsRunning() && (isAnswering || next < steps.size()) && std::chrono::steady_clock::now() < deadline) {
        while (next < steps.size()) { // the first words go before the agent is ready, as in a conversation
            const Json& step = steps[next];
            const bool isStop = step.contains("stop");
            if (isStop ? !seen["events"].dump().contains(TextOf(step, "stop")) : isAnswering) break;
            ++next;
            if (isStop) link->Interrupt();
            else if (step.contains("mode")) link->SetMode(TextOf(step, "mode"));
            else link->SendPrompt(TextOf(step, "say")), isAnswering = true;
        }
        for (const Json& event : link->Read()) {
            seen["events"].push_back(event);
            if (TextOf(event, "type") == "control_request" && wanted.contains("answer")) link->AnswerPermission(TextOf(event, "request_id"), PartOf(wanted, "answer"));
            else if (TextOf(event, "type") == "result") isAnswering = false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    seen["runs"] = link->IsRunning(), seen["mode"] = link->Mode();
    for (const char* mode : {"default", "acceptEdits", "auto", "plan", "bypassPermissions"}) seen["needs"][mode] = link->NeedsNewStart(mode);
    link->End();
    return seen;
}

} // namespace

int main(int count, char** given) {
    const std::string what = count > 2 ? given[1] : "";
    Json answer;
    if (what == "never") {
        answer = {{"never", NeverAsks(given[2], count > 3 ? given[3] : "", count > 4 ? given[4] : "")}};
    } else if (what == "find") {
        const std::vector<ProviderSpec> custom = ParseCustomAcpAgents(std::string("Mine=") + given[2]);
        answer = {{"custom", custom.empty() ? "" : custom.front().program.generic_string()}, {"codex", CodexLink::Find().generic_string()}};
    } else if (what == "run") {
        answer = RunAgent(given[2], Json::parse(std::string{std::istreambuf_iterator<char>(std::cin), {}}));
    } else {
        std::cerr << "unknown probe command: " << what << "\n";
        return 1;
    }
    std::cout << answer.dump() << "\n";
    return 0;
}
