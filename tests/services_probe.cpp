// The parts of the AI services that know no network, and the sender of requests, for test_services.py. Each command takes a file of
// JSON and prints what came of it.
#include "nexthost/services/env_files.h"
#include "nexthost/services/jobs.h"
#include "nexthost/services/project_files.h"
#include "platform/secrets.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include <cstdio>
#include <deque>

using namespace next;
using namespace next::services;

namespace {

constexpr int64_t kStart = 1'800'000'000;
double g_clock = 0;

Answer AnswerNamed(const std::string& name) {
    const std::map<std::string, Answer> all = {{"done", Answer::Done}, {"working", Answer::Working}, {"empty", Answer::Empty}, {"slow", Answer::Slow}, {"refused", Answer::Refused}, {"badKey", Answer::BadKey}, {"broken", Answer::Broken}};
    return all.at(name);
}
const char* NameOf(Answer answer) {
    constexpr const char* kNames[] = {"done", "working", "empty", "slow", "refused", "badKey", "broken"};
    return kNames[static_cast<int>(answer)];
}

/// A service whose answers the test wrote.
Service Made(const char* id, const char* name) {
    return {.id = id, .name = name, .kinds = {Kind::Image}, .ready = {Kind::Image}, .addresses = {"https://service.example/"},
            .begin = [](const Service&, const Work&) { return WebRequest{.address = "begin"}; }, .look = [](const Service&, const std::string& handle) { return WebRequest{.address = "look " + handle}; }};
}

/// The same for one that takes the pictures before the work.
Service Uploading(Service service) {
    service.mostPictures = 4;
    service.upload = [](const Service&, const Work::Picture& picture) { return WebRequest{.address = "upload " + picture.bytes}; };
    service.begin = [](const Service&, const Work& work) {
        std::string address = "begin";
        for (const Work::Picture& picture : work.from) address += " " + picture.handle;
        return WebRequest{.address = address};
    };
    return service;
}

/// The host is killed at this point.
struct HostEnds {};

/// One job through services that answer what the test says, with a clock that jumps to the next thing to do.
Json Play(const Json& scene) {
    ServiceList services = {Made("first", "First"), Made("second", "Second"), Made("third", "Third")};
    if (scene.contains("from")) services[0] = Uploading(services[0]), services[1].mostPictures = 4;
    std::map<std::string, std::deque<Json>> answers;
    for (const auto& [id, list] : scene["answers"].items()) answers[id] = std::deque<Json>(list.begin(), list.end());
    const Json without = scene.value("without", Json::array());
    Choices choices;
    choices.Read(PathFrom(scene["file"].get<std::string>()));
    for (const Json& id : scene.value("off", Json::array())) choices.Turn(id, false);
    if (scene.contains("order")) choices.SetOrder(services, Kind::Image, scene["order"].get<std::vector<std::string>>());
    const auto isIn = [&](const char* list, const Service& service) { return std::ranges::contains(scene.value(list, Json::array()), Json(service.id)); };
    for (Service& service : services) service.isPaidByUse = isIn("paid", service), service.takesCredit = isIn("credit", service), service.isOwn = isIn("own", service);
    std::deque<Json> person;
    for (const Json& each : scene.value("person", Json::array())) person.push_back(each);
    Json questions = Json::array();
    Json asked = Json::array(), events = Json::array(), jobs = Json::array();
    std::string kept;
    std::unique_ptr<Jobs> all;
    Ceiling ceiling;
    if (scene.contains("limits")) {
        ceiling.Open(PathFrom(scene["ceiling"].get<std::string>()));
        for (const auto& [id, most] : scene["limits"].items()) ceiling.SetLimit(id, "image", most);
    }
    bool hasEnded = false;
    const auto reply = [&](const Service& service, const std::string& address) {
        asked.push_back({service.id, address, static_cast<int64_t>(g_clock)});
        std::deque<Json>& left = answers[service.id];
        if (left.empty()) throw std::runtime_error(std::string(service.id) + " was asked once too often");
        const Json next = left.front();
        left.pop_front();
        if (next["answer"] == "end") throw HostEnds();
        Outcome outcome{.answer = AnswerNamed(next["answer"]), .reason = next.value("reason", ""), .until = next.contains("in") ? kStart + static_cast<int64_t>(g_clock) + next["in"].get<int64_t>() : 0, .mayBeMade = next.value("mayBeMade", false), .isOver = next.value("isOver", false), .handle = next.value("handle", "")};
        for (int i = 0; i < next.value("results", outcome.answer == Answer::Done ? 1 : 0); ++i) outcome.results.push_back({.bytes = "bytes", .file = service.isOwn ? "own-file" : ""});
        return outcome;
    };
    const auto open = [&] { return std::make_unique<Jobs>(services, choices, Jobs::Outside{
        .steady = [] { return g_clock; },
        .now = [] { return kStart + static_cast<int64_t>(g_clock); },
        .hasKey = [&](const Service& service) { return !std::ranges::contains(without, Json(service.id)); },
        .send = [&](const Service& service, WebRequest request, std::function<void(Outcome)> done) {
            done(reply(service, request.address));
        },
        .keep = [&] { kept = all->Kept().dump(); },
        .picture = [](const Job&, const std::string& from) { return Work::Picture{"image/png", from}; },
        .texts = [](const Job&) { return std::vector<Work::File>(); },
        .save = [](const Job& job, const std::string&) { return "file-" + std::to_string(job.files.size() + 1); },
        .whyNot = [&](const Service&, const Job&) { return hasEnded ? scene.value("whyNotAfter", "") : ""; },
        .begin = [&](const Job& job) { return reply(*Find(services, job.service), "begin"); },
        .look = [&](const Job& job) { return reply(*Find(services, job.service), "look " + job.handle); },
        .tell = [&](const char* kind, const std::string& text, const Service& service, const Job*) { events.push_back({kind, service.id, text}); },
        .ceiling = scene.contains("limits") ? &ceiling : nullptr}); };
    all = open();
    for (int i = 0; i < scene.value("jobs", 1); ++i) {
        if (i) g_clock += scene.value("later", 0.0);
        if (i && scene.value("restarts", false)) {
            const Json before = all->Kept();
            all = open(), all->Resume(before);
        }
        std::string refused;
        const Job* job = nullptr;
        try {
            Work work;
            const std::vector<std::string> from = scene.value("from", std::vector<std::string>());
            for (const std::string& each : from) work.from.push_back({"image/png", each});
            job = &all->Add({.work = std::make_shared<const Work>(std::move(work)), .from = from, .count = scene.value("count", 1), .asked = scene.value("asked", "")});
        } catch (const std::runtime_error& wrong) {
            refused = wrong.what();
        }
        while (job && job->state == Job::State::Working) try {
            all->Update();
            if (!job->question) {
                g_clock = std::max(g_clock, job->at);
                continue;
            }
            questions.push_back({job->service, job->question->why, Jobs::ThingsOf(*job)});
            if (person.empty()) {
                g_clock = job->question->endsAt; // nobody is there
                continue;
            }
            const std::string reply = person.front()[0];
            all->Answer(job->question->id, reply == "once" ? Jobs::Reply::Once : reply == "today" ? Jobs::Reply::Today : Jobs::Reply::No, person.front()[1]);
            person.pop_front();
        } catch (const HostEnds&) {
            const std::string id = job->id;
            hasEnded = true;
            all = open(), all->Resume(Json::parse(kept)), job = all->Find(id);
        }
        if (!job) jobs.push_back({{"refused", refused}});
        else jobs.push_back({{"id", job->id}, {"state", job->state == Job::State::Done ? "done" : "failed"}, {"service", job->service}, {"files", job->files}, {"note", job->note}, {"problem", job->problem}, {"seconds", job->ended - job->began}});
    }
    choices.Write();
    Json used = Json::object();
    if (scene.contains("limits")) {
        const Json state = ceiling.State(kStart + static_cast<int64_t>(g_clock));
        for (const auto& [id, kinds] : state["weeks"].value(std::to_string(state["week"].get<int64_t>()), Json::object()).items()) used[id] = kinds["image"]["things"];
    }
    return {{"jobs", jobs}, {"asked", asked}, {"events", events}, {"questions", questions}, {"used", used}};
}

/// The count of a week by itself: each step is ["limit", kind, most], ["take", kind, things], ["settle", things, dollars] of the last
/// one that was taken, or ["days", how many go by]. Gives what each "take" and "limit" was told, and the count at the end.
Json Count(const Json& scene) {
    Ceiling ceiling;
    ceiling.Open(PathFrom(scene["ceiling"].get<std::string>()));
    Json said = Json::array();
    int64_t now = scene.value("start", kStart);
    Ceiling::Held held;
    for (int i = 0; i < scene.value("times", 1); ++i)
        for (const Json& step : scene["steps"]) {
            const std::string what = step[0];
            if (what == "days") now += step[1].get<int64_t>() * 24 * 60 * 60;
            else if (what == "take") said.push_back(ceiling.Take("first", "First", step[1], step[2], now, held));
            else if (what == "settle") ceiling.Settle(held, {.things = step[1], .dollars = step[2]});
            else try {
                    ceiling.SetLimit("first", step[1], step[2]);
                } catch (const std::runtime_error& wrong) {
                    said.push_back(wrong.what());
                }
        }
    const Json state = ceiling.State(now);
    return {{"said", said}, {"now", state["weeks"].value(std::to_string(state["week"].get<int64_t>()), Json::object()).value("first", Json::object())}, {"weeks", state["weeks"].size()}, {"limits", state["limits"]}, {"problem", state["problem"]}};
}

WebReply ReplyFrom(const Json& json) {
    return {.status = json.value("status", 0), .headers = json.value("headers", std::map<std::string, std::string>()), .body = json.contains("body") && !json["body"].is_string() ? json["body"].dump() : json.value("body", ""), .mayHaveArrived = json.value("mayHaveArrived", false), .problem = json.value("problem", "")};
}

Json Read(const Json& scene) {
    const ServiceList services = KnownServices();
    const Service& service = *Find(services, scene.value("service", "router"));
    if (scene.contains("credit")) {
        const std::optional<Credit> credit = service.credit(ReplyFrom(scene));
        return credit ? Json{{"words", credit->words}, {"left", credit->left}, {"isKeyWrong", credit->isKeyWrong}} : Json();
    }
    const Outcome outcome = service.read(ReplyFrom(scene), kStart);
    Json results = Json::array();
    for (const Outcome::Result& each : outcome.results) results.push_back({each.bytes, each.address});
    return {{"answer", NameOf(outcome.answer)}, {"reason", outcome.reason}, {"in", outcome.until ? outcome.until - kStart : 0}, {"mayBeMade", outcome.mayBeMade}, {"isOver", outcome.isOver}, {"handle", outcome.handle}, {"cost", outcome.cost}, {"text", outcome.text}, {"results", results}};
}

Json Write(const Json& scene) {
    const ServiceList services = KnownServices();
    const Service& service = *Find(services, scene.value("service", "router"));
    const std::string kind = scene.value("kind", "image"), what = scene.value("what", "begin");
    Work work{.kind = std::ranges::find_if(Kinds(), [&](const KindWords& words) { return kind == words.id; })->kind, .prompt = scene.value("prompt", ""), .size = scene.value("size", ""), .format = scene.value("format", "png"), .voice = scene.value("voice", ""), .seconds = scene.value("seconds", 0.0),
              .questions = scene.value("questions", std::vector<std::string>()), .options = scene.value("options", std::vector<std::string>()), .levels = scene.value("levels", std::vector<std::string>())};
    for (const auto& [name, text] : scene.value("files", Json::object()).items()) work.files.push_back({name, text});
    const auto standard = service.models.find(work.kind);
    work.model = scene.value("model", standard == service.models.end() ? "" : standard->second);
    for (const Json& bytes : scene.value("from", Json::array())) work.from.push_back({"image/png", bytes, "handle-of-" + bytes.get<std::string>()});
    const WebRequest request = what == "look" ? service.look(service, scene["handle"]) : what == "upload" ? service.upload(service, work.from.front()) : what == "balance" ? service.balance(service) : service.begin(service, work);
    const Json body = Json::parse(request.body, nullptr, false);
    return {{"method", request.method}, {"address", request.address}, {"headers", request.headers}, {"body", body.is_discarded() ? Json(request.body) : body}};
}

Json Send(const Json& scene) {
    WebKeys keys{.addresses = scene.value("allowed", std::vector<std::string>())};
    if (scene.contains("key")) keys.keys["key"] = std::make_shared<const SecretText>(scene["key"].get<std::string>());
    const WebReply reply = SendWeb({.method = scene.value("method", "GET"), .address = scene["address"], .headers = scene.value("headers", std::vector<std::pair<std::string, std::string>>()), .body = scene.value("body", ""), .seconds = scene.value("seconds", 10.0)}, keys, scene.value("largest", size_t{1} << 20));
    return {{"status", reply.status}, {"headers", reply.headers}, {"body", reply.body}, {"problem", reply.problem}, {"mayHaveArrived", reply.mayHaveArrived}, {"isTooLarge", reply.isTooLarge}};
}

/// Which names are of files with keys, and which texts have one in them.
Json Keys(const Json& scene) {
    Json names = Json::array(), texts = Json::array();
    for (const Json& each : scene["names"]) names.push_back(IsKeyFile(each));
    for (const Json& each : scene["texts"]) texts.push_back(HasKey(each.get<std::string>()));
    return {{"names", names}, {"texts", texts}};
}

/// Looks for keys in a folder and, for each of `read`, if the key there is the one that the test wrote.
Json Env(const Json& scene) {
    const ServiceList services = KnownServices();
    const std::filesystem::path folder = PathFrom(scene["folder"]);
    Json keys = Json::array(), read = Json::array();
    try {
        const EnvLook look = LookForKeys(folder, services);
        for (const EnvKey& key : look.keys) keys.push_back({key.file, key.variable, key.service, key.same, key.isOfServer});
        for (const Json& each : scene.value("read", Json::array())) try {
                Wiped key;
                ReadEnvKey(folder, each["file"], each["variable"], *Find(services, each["service"].get<std::string>()), key);
                read.push_back(key.text == each["key"].get<std::string>());
            } catch (const std::runtime_error& wrong) {
                read.push_back(wrong.what());
            }
        return {{"keys", keys}, {"files", look.files}, {"others", look.others}, {"withoutKey", look.withoutKey}, {"isCut", look.isCut}, {"read", read}};
    } catch (const std::runtime_error& wrong) {
        return {{"problem", wrong.what()}};
    }
}

} // namespace

int main(int count, char** arguments) {
    if (count < 3) return 2;
    const std::string command = arguments[1];
    const Json scene = Json::parse(ReadFile(PathFrom(arguments[2])));
    Json said;
    if (command == "play") said = Play(scene);
    else if (command == "count") said = Count(scene);
    else if (command == "read") said = Read(scene);
    else if (command == "write") said = Write(scene);
    else if (command == "send") said = Send(scene);
    else if (command == "keys") said = Keys(scene);
    else if (command == "env") said = Env(scene);
    else return 2;
    std::printf("%s\n", said.dump(-1, ' ', false, Json::error_handler_t::replace).c_str());
    return 0;
}
