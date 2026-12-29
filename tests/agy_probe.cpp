// Runs the parsers of src/agent/agy_link.cpp, and AcpLink as Antigravity uses it, for test_agy.py.
// Answers with one JSON line on stdout.
//   agy_probe models          parsed `agy models` rows from stdin
//   agy_probe usage           parsed `agy usage` rows from stdin
//   agy_probe servers         parsed `agy mcp list` rows from stdin
//   agy_probe conversations   parsed `agy conversations list` rows from stdin
//   agy_probe session <agy>   one or two turns with that program, as the JSON of stdin says
#include "agent/acp_link.h"
#include "agent/agy_link.h"
#include "platform/crash_report.h"
#include "platform/json_text.h"
#include <chrono>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>

using namespace next;

void next::WriteLog(std::string_view, std::string_view, std::string_view) {}

int main(int count, char** given) {
    const std::string what = count > 1 ? given[1] : "";
    const std::string arg = count > 2 ? given[2] : "";
    const std::string text{std::istreambuf_iterator<char>(std::cin), {}};

    Json answer;
    if (what == "models") {
        answer = Json::array();
        for (const AgyModelInfo& each : AgyLink::ParseModels(text)) answer.push_back({{"id", each.id}, {"name", each.name}});
    } else if (what == "usage") {
        answer = Json::array();
        for (const AgyUsageLimit& each : AgyLink::ParseUsage(text))
            answer.push_back({{"group", each.group}, {"window", each.window}, {"used", each.used}, {"returns", each.returns}, {"disabled", each.disabled}});
    } else if (what == "servers") {
        answer = Json::array();
        for (const AgyMcpServer& each : AgyLink::ParseServers(text))
            answer.push_back({{"name", each.name}, {"type", each.type}, {"status", each.status}, {"command", each.command}});
    } else if (what == "conversations") {
        answer = Json::array();
        for (const AgyConversationInfo& each : AgyLink::ParseConversations(text))
            answer.push_back({{"id", each.id}, {"modified", each.modified}, {"title", each.title}});
    } else if (what == "session") {
        // Optional scenario config passed as JSON on stdin.
        const Json cfg = text.empty() ? Json::object() : Json::parse(text, nullptr, false);
        const Json opts = cfg.is_object() ? cfg : Json::object();
        const std::string prompt = opts.value("prompt", std::string("hello"));
        const std::string secondPrompt = opts.value("secondPrompt", std::string(""));
        const bool allowPerm = opts.value("allow", true);
        const bool alwaysPerm = opts.value("always", false);
        const bool doCancel = opts.value("cancel", false);

        AcpLink link;
        LinkStart start;
        start.providerId = "antigravity";
        start.program = arg;
        start.folder = std::filesystem::current_path();
        start.model = opts.value("model", std::string("fake-model-a"));
        start.mode = opts.value("mode", std::string("default"));
        start.canBypass = opts.value("canBypass", false);
        start.session = opts.value("session", std::string(""));
        start.goesOn = opts.value("goesOn", false);
        if (const std::string account = opts.value("account", std::string("")); !account.empty()) start.account = account;

        std::string sessionId;
        Json models = Json::array();
        Json modes = Json::array();
        const std::string err = link.Start(
            start,
            [&](const std::string& id) { sessionId = id; },
            [&](const std::vector<ProviderModelInfo>& m, const std::vector<ProviderModeInfo>& mo, const std::string&, const std::string&) {
                for (const auto& each : m) models.push_back({{"id", each.id}, {"name", each.name}});
                for (const auto& each : mo) modes.push_back({{"id", each.id}, {"name", each.name}, {"description", each.description}});
            });
        if (!err.empty()) {
            std::cerr << err << "\n";
            return 1;
        }

        link.SendPrompt(Json::array({{{"type", "text"}, {"text", prompt}}}));
        if (!secondPrompt.empty()) link.SendPrompt(Json::array({{{"type", "text"}, {"text", secondPrompt}}}));

        const int expectedResults = secondPrompt.empty() ? 1 : 2;
        int resultCount = 0;
        bool sentCancel = false;
        Json events = Json::array();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (resultCount < expectedResults && std::chrono::steady_clock::now() < deadline) {
            for (const Json& evt : link.Read()) {
                events.push_back(evt);
                const std::string type = TextOf(evt, "type");
                if (type == "control_request") {
                    link.AnswerPermission(TextOf(evt, "request_id"), {{"behavior", allowPerm ? "allow" : "deny"}, {"updatedPermissions", alwaysPerm ? Json::array({"always"}) : Json::array()}});
                } else if (doCancel && !sentCancel && type == "stream_event") {
                    sentCancel = true;
                    link.Interrupt();
                } else if (type == "result") {
                    ++resultCount;
                }
            }
            if (resultCount < expectedResults) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        bool gotModeUpdate = false;
        if (opts.value("testControls", true)) {
            link.SetModel("fake-model-b");
            link.SetMode("acceptEdits");
            link.SetEffort("high");
            const auto modeDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!gotModeUpdate && std::chrono::steady_clock::now() < modeDeadline) {
                for (const Json& evt : link.Read()) {
                    events.push_back(evt);
                    if (TextOf(evt, "type") == "system" && TextOf(evt, "subtype") == "status" && TextOf(evt, "permissionMode") == "acceptEdits")
                        gotModeUpdate = true;
                }
                if (!gotModeUpdate) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }
        link.End();
        answer = {{"sessionId", sessionId}, {"models", models}, {"modes", modes}, {"events", events}, {"gotResult", resultCount >= expectedResults}, {"resultCount", resultCount}, {"gotModeUpdate", gotModeUpdate}};
    } else {
        std::cerr << "unknown probe command: " << what << "\n";
        return 1;
    }

    std::cout << answer.dump() << "\n";
    return 0;
}
