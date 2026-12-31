// Runs the client of language servers without a window, for test_lsp.py. The input is one JSON, and so is the answer.
//   lsp_probe frames    ["part", ...] as they come from a server: [[message, ...], is it still the protocol]
//   lsp_probe units     [["line", bytes], ...]: [[units, the bytes of these units], ...]
//   lsp_probe bytes     [["line", units], ...]: [bytes, ...]
//   lsp_probe address   ["path", ...]: [[address, key of the address, key of the path], ...]
//   lsp_probe keys      ["address", ...]: [key, ...]
//   lsp_probe plan      {"folder", "answer", "given": [[path, [line, ...]], ...]} of a rename: [[path, text, [[line, column, line, column, text], ...]], ...], or why not
//   lsp_probe client    {"program", "arguments", "root", "limits": {"start", "stop", "flood", "messages"}, "steps": [["open", file, language, text], ...]}
//                       what each step gives, and at the end the longest time in milliseconds that a call into the client took
#include "lsp/client.h"
#include "lsp/edits.h"
#include "lsp/protocol.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include <algorithm>
#include <condition_variable>
#include <iostream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

void next::WriteLog(std::string_view, std::string_view, std::string_view) {}

using namespace next;

namespace {

using Clock = LanguageClient::Clock;

/// What the window is for the editor: it sleeps until somebody wakes it, and never calls the client without need.
class Window {
    template <typename Work>
    auto Timed(Work work) {
        struct Watch {
            double& longest;
            Clock::time_point start = Clock::now();
            ~Watch() { longest = std::max(longest, std::chrono::duration<double, std::milli>(Clock::now() - start).count()); }
        } watch{m_longest};
        return work();
    }

public:
    explicit Window(const Json& script) {
        LanguageClient::Setup setup;
        setup.find = [script] {
            PipedProgram::Launch launch;
            launch.program = PathFrom(script["program"].get<std::string>());
            launch.arguments = script["arguments"].get<std::vector<std::string>>();
            launch.folder = PathFrom(script["root"].get<std::string>());
            launch.problem = script.value("problem", "");
            return launch;
        };
        setup.root = PathFrom(script["root"].get<std::string>());
        setup.wake = [this] {
            const std::scoped_lock lock(m_mutex);
            m_isWoken = true;
            m_wakes += 1;
            m_isDue.notify_all();
        };
        const Json limits = script.value("limits", Json::object());
        setup.limits.start = std::chrono::milliseconds(limits.value("start", 20000));
        setup.limits.stop = std::chrono::milliseconds(limits.value("stop", 3000));
        setup.limits.messagesInFlood = limits.value("messages", 50000);
        Timed([&] { m_client = std::make_unique<LanguageClient>(std::move(setup)); });
    }

    Json Do(const Json& step) {
        const auto name = step[0].get<std::string>();
        const auto text = [&](std::size_t at) { return step[at].get<std::string>(); };
        const auto file = [&] { return PathFrom(text(1)); };
        if (name == "open") return Timed([&] { m_client->Open(file(), text(2), text(3)); }), Json();
        if (name == "change") return Timed([&] { return m_client->Change(file(), text(2)); });
        if (name == "large") { // changes of 1 MB, this many
            for (int i = 0; i < step[2].get<int>(); ++i) Timed([&, large = std::string(1 << 20, 'x')]() mutable { m_client->Change(file(), std::move(large)); });
            return m_client->Unsent();
        }
        if (name == "save") return Timed([&] { m_client->Save(file(), text(2)); }), Json();
        if (name == "close") return Timed([&] { m_client->Close(file()); }), Json();
        if (name == "ask")
            return m_asked = Timed([&] {
                return m_client->Ask(text(1), step[2], [this](const LanguageClient::Answer& answer) { m_answers.push_back(answer ? Json{{"result", *answer}} : Json{{"error", answer.error()}}); },
                                     std::chrono::milliseconds(step.size() > 3 ? step[3].get<int>() : 10000));
            });
        if (name == "cancel") return Timed([&] { m_client->Cancel(m_asked); }), Json();
        if (name == "stop") return Timed([&] { m_client->Stop(); }), Json();
        if (name == "drop") return Timed([&] { m_client.reset(); }), Json();
        if (name == "ready") return Until([&] { return m_client->GetStage() != LanguageClient::Stage::Starting; }), Stage();
        if (name == "ended") return Until([&] { return m_client->GetStage() == LanguageClient::Stage::Ended; }), Stage();
        if (name == "wait") return Until([] { return false; }, step[1].get<double>()), Json();
        if (name == "wakes") return std::exchange(m_wakes, 0);
        if (name == "answer") {
            Until([&] { return !m_answers.empty(); });
            return std::exchange(m_answers, Json::array());
        }
        if (name == "messages") return m_client->TakeMessages();
        if (name == "problems") {
            Json all = Json::array();
            Until([&] {
                for (const ServerProblems& each : m_client->TakeProblems()) {
                    Json found = Json::array();
                    for (const ServerProblem& problem : each.problems) found.push_back({problem.line, problem.from, problem.endLine, problem.end, problem.severity, problem.text, problem.source});
                    all.push_back({each.file, each.version ? Json(*each.version) : Json(), found});
                }
                return !all.empty();
            }, step.size() > 1 ? step[1].get<double>() : 10);
            return all;
        }
        return "unknown step";
    }

    double Longest() const { return m_longest; }

private:
    Json Stage() const { return {static_cast<int>(m_client->GetStage()), m_client->Reason()}; }

    template <typename Is>
    void Until(Is is, double seconds = 10) {
        const Clock::time_point end = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
        while (!is() && Clock::now() < end) {
            Clock::time_point next = end;
            if (const auto wait = m_client->WaitTime()) next = std::min(next, Clock::now() + *wait);
            {
                std::unique_lock lock(m_mutex);
                m_isDue.wait_until(lock, next, [&] { return m_isWoken; });
                m_isWoken = false;
            }
            Timed([&] { m_client->Update(); });
        }
    }

    std::mutex m_mutex;
    std::condition_variable m_isDue;
    bool m_isWoken = false;
    int m_wakes = 0;
    int m_asked = 0;
    double m_longest = 0;
    Json m_answers = Json::array();
    std::unique_ptr<LanguageClient> m_client;
};

Json Run(const std::string& what, const Json& input) {
    Json result = Json::array();
    if (what == "frames") {
        FrameReader reader;
        Json messages = Json::array();
        bool isProtocol = true;
        for (const Json& part : input) isProtocol = isProtocol && reader.Read(part.get<std::string>(), [&](std::string_view message) { messages.push_back(std::string(message)); });
        return {messages, isProtocol};
    }
    if (what == "plan") {
        std::vector<GivenText> given;
        for (const Json& each : input["given"]) given.push_back({PathFrom(each[0].get<std::string>()), each[1].get<std::vector<std::string>>()});
        const auto plan = PlanOf(input["answer"], PathFrom(input["folder"].get<std::string>()), given, 4);
        if (!plan) return plan.error();
        for (const FileChanges& file : *plan) {
            Json changes = Json::array();
            for (const TextChange& each : file.changes) changes.push_back({each.from.line, each.from.column, each.to.line, each.to.column, each.text});
            result.push_back({file.path, file.text, std::move(changes)});
        }
        return result;
    }
    if (what == "client") {
        Window window(input);
        for (const Json& step : input["steps"]) result.push_back(window.Do(step));
        result.push_back(window.Longest());
        return result;
    }
    for (const Json& each : input) {
        if (what == "address") {
            const std::filesystem::path path = PathFrom(each.get<std::string>());
            result.push_back({AddressOf(path), FileKeyOfAddress(AddressOf(path)), FileKeyOf(path)});
        } else if (what == "keys") result.push_back(FileKeyOfAddress(each.get<std::string>()));
        else {
            const auto line = each[0].get<std::string>();
            const int number = each[1].get<int>();
            if (what == "bytes") result.push_back(BytesFromUnits(line, number));
            else result.push_back({UnitsFromBytes(line, number), BytesFromUnits(line, UnitsFromBytes(line, number))});
        }
    }
    return result;
}

} // namespace

int main(int count, char** arguments) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    const std::string text{std::istreambuf_iterator<char>(std::cin), {}};
    std::cout << Run(count > 1 ? arguments[1] : "", Json::parse(text)).dump() << std::flush;
    return 0;
}
