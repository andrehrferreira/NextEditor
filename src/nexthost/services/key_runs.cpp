#include "nexthost/services/key_runs.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/lent_work.h"
#include "nexthost/services/project_files.h"
#include "nexthost/services/questions.h"
#include "nexthost/services/replies.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#include <format>
#include <stdexcept>

namespace next::services {
namespace {

namespace fs = std::filesystem;

constexpr const char *kJobs = "jobs.json", *kEnded = "ended.json", *kAnswer = "answer.json";
constexpr size_t kLongestCost = 60;

using Most = std::expected<double, std::string>;

/// 0 for what is no number of a run.
long long NumberFrom(std::string_view text) {
    long long number = 0;
    const auto [end, problem] = std::from_chars(text.data(), text.data() + text.size(), number);
    return problem == std::errc() && end == text.data() + text.size() && number > 0 ? number : 0;
}

bool IsLendable(const Service& service, Kind kind) { return service.begin && !service.isOwn && !service.isOfLogins && std::ranges::contains(service.ready, kind); }

/// What a day begins with when the person lends it, in the unit of the kind.
double UsualDay(Kind kind) { return kind == Kind::Chat ? 200'000 : kind == Kind::Judge ? 200 : WordsOf(kind).mostInHour; }

/// What a fall left is asked for again only when nothing was sent, and for that its words and pictures have to be there.
[[noreturn]] void StartedAgain() { throw std::runtime_error("That PC started again before it was made"); }

lend::LentRun RunFrom(const fs::path& folder, const Json& ended) {
    lend::LentRun run{.state = ended.at("end") == "made" ? lend::LentRun::State::Made : lend::LentRun::State::Failed, .minutes = ended.at("used"), .end = ended.at("end"), .why = ended.at("why"), .line = ended.at("line")};
    for (const Json& file : ended.at("files")) run.files.push_back({.path = folder / PathFrom(file.at("name").get<std::string>()), .end = file.at("end"), .size = file.at("size")});
    return run;
}

} // namespace

KeyRuns::KeyRuns(const ServiceList& services, Choices& choices, const Ceiling& ceiling, fs::path folder, Outside outside)
    : m_services(services), m_choices(choices), m_ceiling(ceiling), m_folder(std::move(folder)), m_outside(std::move(outside)) {
    m_jobs = std::make_unique<Jobs>(m_services, m_choices, Jobs::Outside{
        .steady = m_outside.steady,
        .now = m_outside.now,
        .hasKey = m_outside.hasKey,
        .send = [this](const Service& service, WebRequest request, std::function<void(Outcome)> done) { Send(service, std::move(request), std::move(done)); },
        .keep = [this] { Write(); },
        .picture = [](const Job&, const std::string&) -> Work::Picture { StartedAgain(); },
        .texts = [](const Job&) -> std::vector<Work::File> { StartedAgain(); },
        .save = [](const Job& job, const std::string& bytes) { return SaveMade(job.project, job.work->kind, job.to, static_cast<int>(job.files.size()) + 1, bytes); },
        // No conversation hears of a request of somebody else.
        .tell = [this](const char* kind, const std::string& text, const Service& service, const Job*) { if (std::string_view(kind) == "service.empty") m_outside.tellEmpty(text, service); },
        .ceiling = &m_ceiling,
        .asksNobody = true});
    std::error_code problem;
    for (const auto& each : fs::directory_iterator(m_folder, problem))
        if (const long long number = NumberFrom(PathText(each.path().filename())); number && fs::exists(each.path() / kEnded, problem)) m_ended.insert(number);
    try {
        if (fs::exists(m_folder / kJobs, problem)) {
            const Json kept = Json::parse(ReadFile(m_folder / kJobs));
            Json works = Json::array();
            for (const Json& each : kept.at("jobs"))
                if (each.at("state") == "working" && !m_ended.contains(NumberFrom(each.at("session").get<std::string>()))) works.push_back(each);
            for (const auto& [number, most] : kept.at("most").items()) m_most[NumberFrom(number)] = most;
            m_jobs->Resume(works);
        }
    } catch (const std::exception&) {
        m_outside.log("What was being made for the team cannot be read");
    }
    Write();
    lend::TheDesk().keys = this;
}

KeyRuns::~KeyRuns() {
    if (lend::TheDesk().keys == this) lend::TheDesk().keys = nullptr;
}

void KeyRuns::Update() {
    for (const auto& done : std::exchange(m_unsent, {})) done({.answer = Answer::Broken});
    m_jobs->Update();
    Write();
    if (m_hasUnwanted) Tidy();
}

void KeyRuns::Send(const Service& service, WebRequest request, std::function<void(Outcome)> done) {
    // After a fall nobody would know that it went out, and it would be paid twice.
    if (!m_isKept) return m_unsent.push_back(std::move(done));
    m_outside.send(service, std::move(request), [done = std::move(done)](Outcome outcome) {
        // What a service says of a fault of its own, or of the network, is for the person of this PC only.
        if (outcome.answer != Answer::Refused) outcome.reason.clear();
        // It began there and failed there. Another try can be paid too, and only one was counted.
        if (outcome.isOver) outcome.mayBeMade = true;
        done(std::move(outcome));
    });
}

// ─── What can be lent ───────────────────────────────────────────────────────

std::pair<const Service*, Kind> KeyRuns::Meant(const std::string& kind) const {
    for (const Service& service : m_services)
        for (const Kind each : service.ready)
            if (IsLendable(service, each) && kind == std::format("{}:{}", service.id, WordsOf(each).id)) return {&service, each};
    return {nullptr, Kind::Image};
}

std::vector<lend::Lendable> KeyRuns::All() const {
    std::vector<lend::Lendable> all;
    const int64_t now = m_outside.now();
    for (const Service& service : m_services)
        for (const Kind kind : service.ready) {
            if (!IsLendable(service, kind)) continue;
            const Standing standing = m_choices.Of(service, kind, m_outside.hasKey(service), now);
            const std::optional<Mark> mark = m_choices.MarkOf(service.id, now);
            const bool isReady = standing == Standing::Ready;
            all.push_back({.kind = std::format("{}:{}", service.id, WordsOf(kind).id), .name = service.name, .title = WordsOf(kind).title, .unit = UnitOf(kind), .usualDay = UsualDay(kind), .takes = IsAnswer(kind) ? 0 : service.mostPictures, .isReady = isReady, .why = isReady ? "" : Words(service, standing, mark ? mark->until : 0, now)});
        }
    return all;
}

Most KeyRuns::MostOf(const std::string& kind, const std::string& work, size_t pictures) const {
    const auto [service, meant] = Meant(kind);
    if (!service) return Most(std::unexpect, "It is not lent");
    if (pictures > service->mostPictures) return Most(std::unexpect, std::format("{} does not take {} pictures to start from", service->name, pictures));
    try {
        const LentWork read = ReadWork(work, meant, pictures);
        return services::MostOf(read.work, read.count);
    } catch (const std::exception& wrong) { return Most(std::unexpect, wrong.what()); }
}

std::string KeyRuns::WhyNot(const std::string& kind, double most) const {
    const auto [service, meant] = Meant(kind);
    if (!service) return "It is not lent";
    const int64_t now = m_outside.now();
    const std::optional<Mark> mark = m_choices.MarkOf(service->id, now);
    if (const Standing standing = m_choices.Of(*service, meant, m_outside.hasKey(*service), now); standing != Standing::Ready) return Words(*service, standing, mark ? mark->until : 0, now);
    return m_ceiling.WhyNot(service->id, service->name, WordsOf(meant).id, most, now);
}

// ─── The runs ───────────────────────────────────────────────────────────────

const Job* KeyRuns::JobOf(long long number) const {
    const auto found = std::ranges::find(m_jobs->All(), std::to_string(number), [](const auto& job) -> const std::string& { return job->session; });
    return found == m_jobs->All().end() ? nullptr : found->get();
}

std::string KeyRuns::MakeLent(long long number, const std::string& kind, const std::vector<fs::path>& pictures, const fs::path& work, double most) {
    if (JobOf(number) || m_ended.contains(number)) return {};
    const std::string bytes = ReadFile(work);
    const Most counted = MostOf(kind, bytes, pictures.size());
    if (!counted) return counted.error();
    if (*counted > most) return "It takes more than what was asked for";
    if (std::string why = WhyNot(kind, *counted); !why.empty()) return why;
    const auto [service, meant] = Meant(kind);
    LentWork read = ReadWork(bytes, meant, pictures.size());
    Job job{.count = read.count, .project = FolderOf(number), .to = "made" + (IsAnswer(meant) ? "" : "." + read.work.format), .session = std::to_string(number), .asked = service->id};
    for (const fs::path& picture : pictures) {
        std::string from = ReadFile(picture);
        const std::string format = FormatOf(from);
        if (!Makes(Kind::Image, format)) return "One of the pictures is not in PNG, JPEG or WebP";
        read.work.from.push_back({.type = "image/" + format, .bytes = std::move(from)});
        job.from.push_back(std::to_string(job.from.size() + 1)); // only how many: after a fall they are not read again
    }
    job.work = std::make_shared<const Work>(std::move(read.work));
    std::error_code problem;
    fs::create_directories(FolderOf(number), problem);
    std::string id;
    try {
        id = m_jobs->Add(std::move(job)).id;
    } catch (const std::exception&) { return "It cannot be asked for now"; }
    m_most[number] = *counted;
    if (Write()) return {};
    m_jobs->Drop(id, "It could not be written down");
    m_most.erase(number);
    return "That PC could not write it down";
}

lend::LentRun KeyRuns::LookAtLent(long long number) const {
    if (m_ended.contains(number)) try {
        return RunFrom(FolderOf(number), Json::parse(ReadFile(FolderOf(number) / kEnded)));
    } catch (const std::exception&) {
        const auto most = m_most.find(number);
        return {.state = lend::LentRun::State::Failed, .minutes = most == m_most.end() ? 0 : most->second, .end = "failed", .why = "What was made cannot be read"};
    }
    const auto most = m_most.find(number);
    if (most == m_most.end()) return {};
    if (JobOf(number)) return {.state = lend::LentRun::State::Runs, .minutes = most->second};
    // Its end could not be written for so long that the runner forgot it.
    return {.state = lend::LentRun::State::Failed, .minutes = most->second, .end = "failed", .why = "What was made is not there"};
}

void KeyRuns::KeepLent(std::set<long long> wanted) {
    m_wanted = std::move(wanted);
    Tidy();
}

void KeyRuns::Tidy() {
    if (!m_wanted) return;
    m_hasUnwanted = false;
    std::vector<std::string> unwanted;
    for (const auto& job : m_jobs->All())
        if (job->state == Job::State::Working && !m_wanted->contains(NumberFrom(job->session))) unwanted.push_back(job->id);
    for (const std::string& id : unwanted) m_jobs->Drop(id, "Nobody wants it any more"); // one that is being sent goes on until its answer
    std::error_code problem;
    std::vector<std::pair<long long, fs::path>> old;
    for (const auto& each : fs::directory_iterator(m_folder, problem)) {
        const long long number = NumberFrom(PathText(each.path().filename()));
        if (!number || m_wanted->contains(number)) continue;
        if (const Job* job = JobOf(number); job && job->state == Job::State::Working) m_hasUnwanted = true;
        else old.emplace_back(number, each.path());
    }
    for (const auto& [number, folder] : old) {
        m_ended.insert(number); // so that its end is not written again
        fs::remove_all(folder, problem);
        m_most.erase(number);
    }
}

// ─── The disk ───────────────────────────────────────────────────────────────

std::string KeyRuns::WriteEnd(const Job& job) {
    Json files = Json::array();
    const auto add = [&](const std::string& name) {
        std::error_code problem;
        const auto size = fs::file_size(job.project / PathFrom(name), problem);
        if (!problem) files.push_back({{"name", name}, {"end", name.substr(name.rfind('.'))}, {"size", size}});
    };
    if (job.state == Job::State::Done && IsAnswer(job.work->kind)) {
        const Json answer = {{"text", job.text}, {"tokensIn", job.tokensIn}, {"tokensOut", job.tokensOut}, {"isCut", job.isCut}};
        if (std::string wrong = WriteWhole(job.project / kAnswer, answer.dump(-1, ' ', false, Json::error_handler_t::replace)); !wrong.empty()) return wrong;
        add(kAnswer);
    } else std::ranges::for_each(job.files, add);
    // Of three pictures two can be there, and those are paid.
    const bool isMade = !files.empty();
    const Service* service = services::Find(m_services, job.service);
    Json line = {{"model", !job.model.empty() || !service ? job.model : m_choices.ModelOf(*service, job.work->kind)}, {"cost", CutText(job.cost, kLongestCost)}, {"seconds", job.ended - job.began}, {"tokensIn", job.tokensIn}, {"tokensOut", job.tokensOut}};
    // The service took nothing, such as without credit, so who asked may go to another one.
    const bool isRefused = !isMade && job.state == Job::State::Failed && !job.left.empty() && job.used == 0;
    const std::string why = isMade ? "" : isRefused ? job.left.back().why : job.problem.empty() ? "What was made is not there" : job.problem;
    const Json ended = {{"end", isMade ? "made" : isRefused ? "refused" : "failed"}, {"used", job.used}, {"why", why}, {"files", std::move(files)}, {"line", std::move(line)}};
    return WriteWhole(job.project / kEnded, ended.dump(1, ' ', false, Json::error_handler_t::replace));
}

bool KeyRuns::Write() {
    std::string wrong = m_choices.Write(); // the number of the next job, which is never given twice
    std::error_code problem;
    fs::create_directories(m_folder, problem);
    for (const auto& job : m_jobs->All()) {
        const long long number = NumberFrom(job->session);
        if (job->state == Job::State::Working || m_ended.contains(number)) continue;
        if (std::string why = WriteEnd(*job); why.empty()) m_ended.insert(number);
        else wrong = std::move(why);
    }
    if (wrong.empty()) {
        Json jobs = Json::array(), most = Json::object();
        for (Json& each : m_jobs->Kept())
            if (each.at("state") == "working") {
                const long long number = NumberFrom(each.at("session").get<std::string>());
                if (const auto found = m_most.find(number); found != m_most.end()) most[std::to_string(number)] = found->second;
                jobs.push_back(std::move(each));
            }
        std::string kept = Json{{"jobs", std::move(jobs)}, {"most", std::move(most)}}.dump(1, ' ', false, Json::error_handler_t::replace);
        if (kept != m_kept || !m_isKept) wrong = WriteWhole(m_folder / kJobs, kept);
        if (wrong.empty()) m_kept = std::move(kept);
    }
    if (!wrong.empty() && m_isKept) m_outside.log("What is being made for the team could not be written: " + wrong);
    return m_isKept = wrong.empty();
}

} // namespace next::services
