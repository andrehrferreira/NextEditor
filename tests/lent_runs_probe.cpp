#include "nexthost/services/key_runs.h"
#include "nexthost/services/replies.h"
#include "platform/files.h"
#include <cstdio>
#include <deque>
#include <exception>

/// For tests/test_lent_runs.py: reads {"copies", "now", "steps": [[what, ...]]} and writes the answer of each step as one list. The test is
/// the network: it gives what the services answer, and it gets what was sent. "open" is a host that begins in a folder: what was on its
/// way before is lost. With "copies" the whole folder is copied there before each request goes out and after each step, as a fall at that
/// moment leaves it.
int main(int count, char** values) try {
    using namespace next;
    namespace fs = std::filesystem;
    if (count != 2) return 2;
    const Json asked = Json::parse(ReadFile(PathFrom(values[1])));
    const services::ServiceList all = services::KnownServices();
    const int64_t begin = asked.at("now");
    double passed = 0;
    fs::path folder;
    int copies = 0;
    Json sent = Json::array(), told = Json::array(), logged = Json::array();
    struct Waiting {
        const services::Service* service;
        std::function<void(services::Outcome)> done;
    };
    std::deque<Waiting> waiting;
    std::unique_ptr<services::Choices> choices;
    std::unique_ptr<services::Ceiling> ceiling;
    std::unique_ptr<services::KeyRuns> runs;
    const auto now = [&] { return begin + static_cast<int64_t>(passed); };
    const auto copy = [&] {
        if (asked.contains("copies")) fs::copy(folder, PathFrom(asked.at("copies").get<std::string>()) / std::to_string(copies++), fs::copy_options::recursive);
    };
    Json answers = Json::array();
    for (const Json& step : asked.at("steps")) {
        const std::string what = step.at(0);
        const auto text = [&](size_t at) { return step.at(at).get<std::string>(); };
        Json answer;
        if (what == "open") {
            runs.reset(), waiting.clear();
            folder = PathFrom(text(1));
            fs::create_directories(folder);
            choices = std::make_unique<services::Choices>(), ceiling = std::make_unique<services::Ceiling>();
            answer = choices->Read(folder / "choices.json");
            ceiling->Open(folder / services::kCeilingFile);
            runs = std::make_unique<services::KeyRuns>(all, *choices, *ceiling, folder / "lent", services::KeyRuns::Outside{
                .steady = [&] { return passed; },
                .now = now,
                .hasKey = [](const services::Service&) { return true; },
                .send = [&](const services::Service& service, WebRequest request, std::function<void(services::Outcome)> done) {
                    copy();
                    sent.push_back({{"service", service.id}, {"method", request.method}, {"address", request.address}});
                    waiting.push_back({&service, std::move(done)});
                },
                .tellEmpty = [&](const std::string& words, const services::Service&) { told.push_back(words); },
                .log = [&](const std::string& problem) { logged.push_back(problem); }});
        } else if (what == "make") {
            const fs::path work = folder / "work.json";
            if (const std::string wrong = WriteWhole(work, text(3)); !wrong.empty()) throw std::runtime_error(wrong);
            std::vector<fs::path> pictures;
            for (const Json& each : step.at(4)) pictures.push_back(PathFrom(each.get<std::string>()));
            answer = runs->MakeLent(step.at(1), text(2), pictures, work, step.at(5));
        } else if (what == "update") {
            passed += step.at(1).get<double>();
            sent = Json::array();
            runs->Update();
            answer = sent;
        } else if (what == "answer") {
            if (waiting.empty()) throw std::runtime_error("Nothing was sent");
            const Waiting first = std::move(waiting.front());
            waiting.pop_front();
            services::Outcome outcome = first.service->read({.status = step.at(1), .headers = step.at(2), .body = text(3), .mayHaveArrived = true}, now());
            // The host gets these files before it goes on.
            for (services::Outcome::Result& result : outcome.results)
                if (!result.address.empty()) result.bytes = ReadFile(PathFrom(result.address));
            first.done(std::move(outcome));
        } else if (what == "look") {
            const lend::LentRun run = runs->LookAtLent(step.at(1));
            Json files = Json::array();
            for (const lend::LentRun::File& file : run.files) files.push_back({PathText(file.path), file.end, file.size});
            answer = {{"state", static_cast<int>(run.state)}, {"used", run.minutes}, {"end", run.end}, {"why", run.why}, {"files", files}, {"line", run.line}};
        } else if (what == "keep") runs->KeepLent(step.at(1).get<std::set<long long>>());
        else if (what == "all") {
            answer = Json::array();
            for (const lend::Lendable& each : runs->All()) answer.push_back({{"kind", each.kind}, {"name", each.name}, {"title", each.title}, {"takes", each.takes}, {"isReady", each.isReady}, {"why", each.why}});
        } else if (what == "most") {
            const auto most = runs->MostOf(text(1), text(2), step.at(3));
            answer = most ? Json(*most) : Json(most.error());
        } else if (what == "why") answer = runs->WhyNot(text(1), step.at(2));
        else if (what == "limit") ceiling->SetLimit(text(1), text(2), step.at(3));
        else if (what == "own") { // a request of the person themselves, which took all that it could
            services::Ceiling::Held held;
            answer = ceiling->Take(text(1), text(1), text(2), step.at(3), now(), held);
        } else if (what == "week") answer = ceiling->State(now());
        else if (what == "turn") choices->Turn(text(1), step.at(2));
        else if (what == "told") answer = {{"told", told}, {"logged", logged}};
        else return 3;
        copy();
        answers.push_back(std::move(answer));
    }
    runs.reset();
    std::puts(answers.dump().c_str());
    return 0;
} catch (const std::exception& wrong) {
    std::fputs(wrong.what(), stderr);
    return 4;
}
