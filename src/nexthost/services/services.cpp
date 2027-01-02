#include "nexthost/services/services.h"
#include "nexthost/services/project_files.h"
#include "nexthost/services/replies.h"
#include "platform/files.h"
#include "platform/secret_text.h"
#include "platform/secrets.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <thread>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace next::services {
namespace {

constexpr size_t kLargestAnswer = 200 << 20, kLargestBalance = 1 << 20, kLongestReason = 600;
/// Seconds between two questions about the credit of a service, unless something was made with it.
constexpr double kCreditEvery = 600;
/// Seconds between two looks if another program wrote the file of the keys.
constexpr double kKeysEvery = 1;
constexpr unsigned long kFirstLook = 500; // milliseconds that the start waits for who is writing it
constexpr const char *kPart = "services", *kChoices = "state.json", *kKeys = "keys.dat", *kJobs = "jobs.json", *kStandIns = "stand-ins.json";
constexpr const char *kStandIn = "stand-in", *kStandInName = "Stand-in";
constexpr const char* kLends = "lends"; // in the file of the stand-ins: the folder that stands for a team

int64_t Now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
double Steady() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

/// The words of a service, without what looks like a secret and not longer than a person reads.
std::string Readable(const std::string& reason) {
    std::string text = HideSecrets(reason);
    return text.size() <= kLongestReason ? text : CutText(text, kLongestReason) + "...";
}

/// A service can repeat the key that it got, and HideSecrets knows only how the keys of some services look. So a text with the key itself
/// goes whole, before anything cuts it.
void HideKeys(Outcome& outcome, const WebKeys& keys) {
    for (const auto& [name, secret] : keys.keys) {
        if (!secret || !secret->Size()) continue;
        Wiped key;
        key.text.reserve(secret->Size());
        secret->AppendTo(key);
        for (std::string* text : {&outcome.reason, &outcome.progress, &outcome.note, &outcome.cost, &outcome.text})
            if (text->contains(key.text)) *text = "Its answer had the key in it, so it is not shown";
    }
}

/// Everything that waits for the network: the request, what its answer means, and the files that it only gave the address of.
Outcome Ask(const Service& service, const WebRequest& request, const WebKeys& keys) {
    Outcome outcome = service.read(SendWeb(request, keys, kLargestAnswer), Now());
    for (Outcome::Result& result : outcome.results) {
        if (result.address.empty()) continue;
        const bool isAllowed = result.address.starts_with("https://") || IsUnder(result.address, service.addresses);
        const WebReply file = isAllowed ? SendWeb({.address = result.address}, {}, kLargestAnswer) : WebReply{.problem = "its address is not one that a file comes from"};
        if (file.status != 200) return {.answer = Answer::Broken, .reason = "It was made, but the file did not come: " + (file.problem.empty() ? "status " + std::to_string(file.status) : file.problem), .mayBeMade = true};
        result.bytes = file.body;
    }
    return outcome;
}

} // namespace

void Services::Open(HostBase& host) {
    const std::filesystem::path store = host.Store(kPart);
    std::error_code problem;
    std::filesystem::create_directories(store, problem);
    if (host.IsHidden()) TakeStandIns(store / kStandIns);
    if (const std::string wrong = m_choices.Read(store / kChoices); !wrong.empty()) host.Log(LogLevel::Warning, kPart, wrong);
    m_keys.Open(store / kKeys);
    m_ceiling.Open(store / kCeilingFile), m_used = m_ceiling.State(Now());
    m_keys.Look(kFirstLook);
    if (const std::string wrong = m_own.Open(store); !wrong.empty()) host.Log(LogLevel::Warning, kPart, wrong);
    m_jobs = std::make_unique<Jobs>(m_services, m_choices, Jobs::Outside{
        .steady = Steady,
        .now = Now,
        .hasKey = [this](const Service& service) { return IsSetUp(service); },
        .send = [this, &host](const Service& service, WebRequest request, std::function<void(Outcome)> done) { Send(host, service, std::move(request), std::move(done)); },
        .keep = [this, &host] { Write(host); },
        .picture = [](const Job& job, const std::string& from) { return ReadPicture(job.project, from); },
        .texts = [](const Job& job) { return ReadTexts(job.project, job.from, kMostText); },
        .save = [&host](const Job& job, const std::string& bytes) {
            std::string file = SaveMade(job.project, job.work->kind, job.to, job.files, bytes, job.wasCut);
#ifdef _WIN32
            if (host.Team().diesAt == "service-saved") TerminateProcess(GetCurrentProcess(), 9); // in a check: before Write says that it is there
#else
            if (host.Team().diesAt == "service-saved") _exit(9); // in a check: before Write says that it is there
#endif
            return file;
        },
        .whyNot = [this](const Service& service, const Job& job) { return !service.lender.empty() ? m_teamKeys.WhyNot(service, job) : service.isOfTeam ? m_team.WhyNot(*job.work) : m_own.WhyNot(*job.work); },
        .begin = [this](const Job& job) { const Service& service = *Find(m_services, job.service); return !service.lender.empty() ? m_teamKeys.Begin(service, job) : service.isOfTeam ? m_team.Begin(job) : m_own.Begin(job); },
        .look = [this](const Job& job) { const Service& service = *Find(m_services, job.service); return !service.lender.empty() ? m_teamKeys.LookAt(service, job) : service.isOfTeam ? m_team.Look(job) : m_own.Look(job); },
        .tell = [this, &host](const char* kind, const std::string& text, const Service& service, const Job* job) { Tell(host, kind, text, service, job); },
        .ceiling = &m_ceiling});
    Resume(host);
    m_lent = std::make_unique<KeyRuns>(m_services, m_choices, m_ceiling, store / "lent", KeyRuns::Outside{
        .steady = Steady,
        .now = Now,
        .hasKey = [this](const Service& service) { return IsSetUp(service); },
        .send = [this, &host](const Service& service, WebRequest request, std::function<void(Outcome)> done) { Send(host, service, std::move(request), std::move(done)); },
        .tellEmpty = [this, &host](const std::string& text, const Service& service) { Tell(host, "service.empty", text, service, nullptr); },
        .log = [&host](const std::string& problem) { host.Log(LogLevel::Error, kPart, problem); }});
    m_programs.Open(store, [this, &host, arrived = m_arrived](std::shared_ptr<ProgramRequest> request) {
        {
            const std::scoped_lock lock(arrived->mutex);
            arrived->all.push_back([this, &host, request = std::move(request)] { TakeProgram(host, request); });
        }
        host.Wake();
    });
    m_version = Now() * 1000; // of another life of the host than any before
    m_board = Board(), m_asksVersion = m_version;
}

void Services::TakeStandIns(const std::filesystem::path& file) {
    const Json addresses = Json::parse(ReadFile(file), nullptr, false);
    if (addresses.is_object() && addresses.contains(kStandIn)) {
        Service another = *Find(m_services, "router");
        another.id = kStandIn, another.name = kStandInName;
        m_services.push_back(std::move(another));
    }
    if (addresses.is_object() && addresses.contains(kLends)) m_team.StandIn(StandInBorrower(PathFrom(addresses[kLends].get<std::string>())));
    for (Service& service : m_services) {
        const std::string address = addresses.is_object() ? addresses.value(service.id, "") : "";
        if (IsOwnComputer(address)) service.addresses = {address};
        else service.begin = nullptr; // a check never reaches a real service, and not the router of the person either
    }
}

void Services::Send(HostBase& host, const Service& service, WebRequest request, std::function<void(Outcome)> done) {
    Run(host, service, [this, &service, request = std::move(request), done = std::move(done)](const WebKeys& keys) -> std::function<void()> {
        Outcome outcome;
        try {
            outcome = Ask(service, request, keys);
            HideKeys(outcome, keys);
            outcome.reason = Readable(outcome.reason);
        } catch (const std::exception&) {
            outcome = {.answer = Answer::Broken, .reason = "Its answer was not understood", .mayBeMade = true};
        }
        return [this, &service, done, outcome = std::move(outcome)] {
            if (outcome.answer == Answer::Done || outcome.answer == Answer::Empty) m_left[service.id].askedAt = 0; // another credit is left now
            done(outcome);
        };
    });
}

void Services::Run(HostBase& host, const Service& service, std::function<std::function<void()>(const WebKeys&)> work) {
    // A service lives as long as the host and never moves. Nothing of it changes after Open, except for those of the team, which ask nobody here.
    std::thread([&host, arrived = m_arrived, keys = m_keys.For(service), work = std::move(work)] {
        std::function<void()> then = work(keys);
        {
            const std::scoped_lock lock(arrived->mutex);
            arrived->all.push_back(std::move(then));
        }
        host.Wake();
    }).detach();
}

void Services::LookAtKeys(HostBase& host) {
    if (const double now = Steady(); now - m_lookedAt < kKeysEvery) return;
    else m_lookedAt = now;
    for (const std::string& id : m_keys.Look())
        if (const Service* service = Find(m_services, id)) KeyChanged(host, *service, "changed by a window");
    if (m_keys.Problem() == m_keysProblem) return;
    m_keysProblem = m_keys.Problem();
    if (!m_keysProblem.empty()) host.Log(LogLevel::Warning, kPart, m_keysProblem);
}

void Services::LookAtCredits(HostBase& host) {
    const double now = Steady();
    if (now > m_watchedUntil) return;
    for (const Service& service : m_services) {
        if (!service.balance || !service.begin || !m_keys.Has(service.id) || !m_choices.IsOn(service.id)) continue;
        Left& left = m_left[service.id];
        if (left.isAsking || (left.askedAt && now - left.askedAt < kCreditEvery)) continue;
        left.isAsking = true, left.askedAt = now;
        Run(host, service, [this, &host, &service, now](const WebKeys& keys) -> std::function<void()> {
            std::optional<Credit> credit;
            try {
                credit = service.credit(SendWeb(service.balance(service), keys, kLargestBalance));
            } catch (const std::exception&) {
                credit.reset(); // the page shows none, and the work goes on without it
            }
            return [this, &host, &service, credit, now] { TakeCredit(host, service, credit, now); };
        });
    }
}

void Services::TakeCredit(HostBase& host, const Service& service, const std::optional<Credit>& credit, double askedAt) {
    Left& left = m_left[service.id];
    left.isAsking = false;
    if (left.askedAt != askedAt || !m_keys.Has(service.id)) return; // of another key, or from before something was made
    const std::optional<Credit> before = std::exchange(left.credit, credit);
    if (!credit) return;
    const int64_t now = Now();
    if (credit->isKeyWrong) {
        left.credit.reset();
        if (m_choices.Put(service.id, {.answer = Answer::BadKey, .since = now}, now)) Tell(host, "service.empty", std::string(service.name) + " did not take its key", service, nullptr);
    } else if (before && credit->left > before->left && m_choices.MarkOf(service.id, now)) m_choices.TakeMark(service.id); // it was filled again
}

void Services::Tell(HostBase& host, const char* kind, const std::string& text, const Service& service, const Job* job) const {
    HostEvent event{.kind = kind, .text = text, .more = {{"service", service.id}}};
    if (job) event.folder = PathText(job->project), event.project = PathText(job->project.filename()), event.session = job->session, event.more["job"] = job->id;
    host.Publish(std::move(event));
    host.Log(LogLevel::Info, kPart, std::format("{} {}{}{}", kind, service.id, job ? " " : "", job ? job->id : ""));
}

void Services::Update(HostBase& host) {
    std::vector<std::function<void()>> arrived;
    {
        const std::scoped_lock lock(m_arrived->mutex);
        arrived.swap(m_arrived->all);
    }
    for (const std::function<void()>& each : arrived) each();
    LookAtKeys(host);
    m_teamKeys.Look(m_services);
    m_jobs->Update();
    m_lent->Update();
    m_programs.Update();
    AnswerPrograms();
    LookAtCredits(host);
    // The addresses for conversations count in it too. Nobody else reads it, so without the page it can wait.
    if (const double now = Steady(); now < m_watchedUntil && now - m_usedAt >= kKeysEvery) m_used = m_ceiling.State(Now()), m_usedAt = now;
    if (Json asks = Questions(); asks != m_asks) m_asks = std::move(asks), ++m_asksVersion;
    if (Json board = Board(); board != m_board) m_board = std::move(board), ++m_version;
    Write(host);
    m_own.Tidy(m_jobs->All()); // after it is on the disk that they are not needed any more
    m_team.Tidy(m_jobs->All(), TeamKeys::Wanted(m_jobs->All()));
}

void Services::Write(HostBase& host) {
    if (const std::string problem = m_choices.Write(); !problem.empty()) host.Log(LogLevel::Error, kPart, "What was chosen could not be written: " + problem);
    std::string kept = m_jobs->Kept().dump(1, ' ', false, Json::error_handler_t::replace);
    if (kept == m_kept) return;
    if (const std::string problem = WriteWhole(host.Store(kPart) / kJobs, kept); !problem.empty()) host.Log(LogLevel::Error, kPart, "What is being made could not be written, and is lost if the host ends: " + problem);
    m_kept = std::move(kept);
}

void Services::Resume(HostBase& host) {
    const std::filesystem::path file = host.Store(kPart) / kJobs;
    std::error_code problem;
    if (!std::filesystem::exists(file, problem)) return;
    try {
        const Json kept = Json::parse(ReadFile(file));
        m_teamKeys.Know(m_services, kept);
        m_jobs->Resume(kept);
    } catch (const std::exception&) {
        host.Log(LogLevel::Warning, kPart, "What was being made before cannot be read");
    }
}

void Services::Describe(Json& status) const {
    status["jobs"] = m_jobs ? std::ranges::count_if(m_jobs->All(), [](const auto& job) { return job->state == Job::State::Working; }) : 0;
}

namespace {
const HostPartEntry kEntry(kPart, [] () -> std::unique_ptr<HostPart> { return std::make_unique<Services>(); });
} // namespace

} // namespace next::services
