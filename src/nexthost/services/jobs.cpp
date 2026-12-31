#include "nexthost/services/jobs.h"
#include "nexthost/services/project_files.h"
#include "platform/files.h"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>
#include <random>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace next::services {
namespace {

// The limit of the moment: at most this many times and this long, and then it is an error.
constexpr int kMostSlow = 3;
constexpr double kFirstRest = 10, kMostRest = 120; // seconds
/// Before the only other try of a service that did not answer.
constexpr double kAfterBroken = 2;
/// Between two looks at something that goes on at a service, how many in a row may fail, and how long it may take.
constexpr double kLookEvery = 5, kMostLook = 30;
constexpr int kMostSilent = 12;
constexpr int64_t kLongestWork = 2 * 3600;
/// Jobs that ended stay for whoever asks.
constexpr int64_t kKept = 3600;
/// The same for answers, of which there can be hundreds: whoever asked has them by then.
constexpr int64_t kAnswerKept = 600;
/// Seconds that the person has to answer a question. After them it is a no.
constexpr int64_t kWaitsForAnswer = 600;
constexpr int64_t kHour = 3600;
constexpr int kMostToday = 1000;

int64_t MidnightAfter(int64_t now) {
    const std::time_t seconds = now;
    std::tm day{};
    localtime_s(&day, &seconds);
    day.tm_hour = 24, day.tm_min = day.tm_sec = 0, day.tm_isdst = -1;
    return std::mktime(&day);
}

/// "GPT has no credit until 18:00".
std::string Words(const Service& service, Standing standing, int64_t until, int64_t now) {
    const std::string when = UntilWords(until, now);
    switch (standing) {
    case Standing::Ready: return std::format("{} is ready", service.name);
    case Standing::NotBuilt: return std::format("{} is not here yet", service.name);
    case Standing::Off: return std::format("{} is off", service.name);
    case Standing::NoKey: return std::format("{} has no key", service.name);
    case Standing::KeyRefused: return std::format("{} did not take its key", service.name);
    case Standing::Empty: break;
    }
    return std::format("{} has no credit{}{}", service.name, when.empty() ? "" : " ", when);
}

std::string Joined(const std::vector<std::string>& parts, const char* between) {
    std::string text;
    for (const std::string& part : parts) text += (text.empty() ? "" : between) + part;
    return text;
}

std::string WithReason(const std::string& what, const std::string& reason) { return reason.empty() ? what : what + ": " + reason; }

} // namespace

std::string Jobs::WhyNot(const Job& job, const Service& service) const {
    const int64_t now = m_outside.now();
    const Standing standing = m_choices.Of(service, job.work->kind, m_outside.hasKey(service), now);
    const std::optional<Mark> mark = m_choices.MarkOf(service.id, now);
    // Nobody knows when some credits come back, so the next one who asks finds out.
    if (standing != Standing::Ready && (standing != Standing::Empty || mark->until)) return Words(service, standing, mark ? mark->until : 0, now);
    if (const size_t pictures = job.work->from.size(); pictures > service.mostPictures) return std::format("{} does not take {} pictures to start from", service.name, pictures);
    return {};
}

Job& Jobs::Add(Job job) {
    if (!job.asked.empty()) {
        const Service* service = services::Find(m_services, job.asked);
        if (!service || !std::ranges::contains(service->kinds, job.work->kind)) throw std::runtime_error(std::format("There is no service {} for this. Ask for services to see them", job.asked));
        if (const std::string why = WhyNot(job, *service); !why.empty()) throw std::runtime_error(why + ". No other service was used, because this one was asked for by name");
    } else {
        std::vector<std::string> reasons;
        for (const std::string& id : m_choices.Order(m_services, job.work->kind)) {
            reasons.push_back(WhyNot(job, *services::Find(m_services, id)));
            if (reasons.back().empty()) break;
        }
        if (reasons.empty() || !reasons.back().empty()) throw std::runtime_error("No service can make it now: " + Joined(reasons, "; ") + ". The person sets them in the page AI Services");
    }
    job.id = "j" + std::to_string(m_choices.NextJob());
    job.began = m_outside.now();
    Job& kept = *m_jobs.emplace_back(std::make_unique<Job>(std::move(job)));
    GoOn(kept);
    return kept;
}

void Jobs::GoOn(Job& job) {
    job.step = Job::Step::Begin, job.slow = job.broken = job.silent = 0, job.waited = 0, job.at = 0;
    job.service.clear(), job.uploaded.clear(), job.question.reset();
    std::vector<std::string> order{job.asked}, reasons;
    if (job.asked.empty()) order = m_choices.Order(m_services, job.work->kind);
    for (const std::string& id : order) {
        const Service& service = *services::Find(m_services, id);
        if (const auto left = std::ranges::find(job.left, id, &Job::Left::service); left != job.left.end()) {
            reasons.push_back(left->why);
            continue;
        }
        const std::string why = WhyNot(job, service);
        if (why.empty()) {
            job.service = id;
            break;
        }
        // What was never set up is nothing that the person has to hear about each time.
        if (const Standing standing = m_choices.Of(service, job.work->kind, m_outside.hasKey(service), m_outside.now()); standing == Standing::Empty || standing == Standing::KeyRefused) reasons.push_back(why);
    }
    if (job.service.empty()) return Fail(job, reasons.empty() ? "No service is left to make it" : Joined(reasons, "; "));
    if (!reasons.empty()) job.note = std::format("{}, so {} makes it", Joined(reasons, " and "), services::Find(m_services, job.service)->name);
}

// ─── The question before something is paid ───────────────────────────────────

std::string Jobs::ThingsOf(const Job& job) {
    const KindWords& words = WordsOf(job.work->kind);
    std::string text = std::format("{} {}", job.count, job.count == 1 ? words.one : words.many);
    if (job.work->kind != Kind::Speech) return text;
    return std::format("{} of {} letters", text, std::ranges::count_if(job.work->prompt, [](char part) { return (static_cast<unsigned char>(part) & 0xC0) != 0x80; }));
}

std::string Jobs::PriceOf(const Job& job) const {
    const Service* service = services::Find(m_services, job.service);
    std::string price = service && service->price ? service->price(WorkFor(job, *service)) : "";
    for (const auto& each : m_jobs | std::views::reverse) {
        if (!IsAnswer(job.work->kind) || each->cost.empty() || each->service != job.service || each->work->kind != job.work->kind) continue;
        return std::format("{}{}. The last request cost {}", price, price.empty() ? "Not known" : "", each->cost);
    }
    return price;
}

std::string Jobs::WhyAsk(const Job& job) const {
    const Service& service = *services::Find(m_services, job.service);
    if (std::ranges::contains(job.allowed, job.service)) return {};
    if (service.isPaidByUse) return std::format("{} is paid by use: each request costs money", service.name);
    if (service.AsksFirst()) return std::format("{} takes credit that was bought before", service.name);
    const KindWords& words = WordsOf(job.work->kind);
    if (!words.mostInHour || job.wasSent || !job.allowed.empty()) return {};
    int made = 0;
    for (const auto& each : m_jobs)
        if (each->wasSent && each->work->kind == job.work->kind && each->began > m_outside.now() - kHour && IsSameProject(each->project, job.project)) made += each->count;
    return made + job.count > words.mostInHour ? std::format("This project had {} {} made in the last hour", made, made == 1 ? words.one : words.many) : "";
}

Jobs::Allowance* Jobs::AllowanceOf(const Job& job) {
    std::erase_if(m_allowances, [&](const Allowance& each) { return each.until <= m_outside.now(); });
    const auto found = std::ranges::find_if(m_allowances, [&](const Allowance& each) { return each.service == job.service && each.kind == job.work->kind && IsSameProject(each.project, job.project); });
    return found == m_allowances.end() ? nullptr : &*found;
}

bool Jobs::WaitsForPerson(Job& job) {
    if (job.step == Job::Step::Look) return false; // it is paid by now, and a look costs nothing
    const std::string why = WhyAsk(job);
    if (why.empty()) return job.question.reset(), false;
    if (Allowance* today = AllowanceOf(job); today && today->left >= job.count) {
        today->left -= job.count, job.allowed.push_back(job.service), job.question.reset();
        return false;
    }
    const Service& service = *services::Find(m_services, job.service);
    if (!job.question) {
        // Another name each time, so that an old answer never counts for this one, also not after the end of a host.
        job.question = {.id = std::format("{}-{}-{:08x}", job.id, job.service, std::random_device{}()), .why = why, .endsAt = m_outside.steady() + kWaitsForAnswer, .until = m_outside.now() + kWaitsForAnswer};
        m_outside.tell("service.asks", std::format("May {} make {}? {}", service.name, ThingsOf(job), why), service, &job);
    } else if (m_outside.steady() >= job.question->endsAt) Deny(job, std::format("Nobody answered in {} minutes if {} may make it, which counts as a no", kWaitsForAnswer / 60, service.name));
    return true;
}

void Jobs::Deny(Job& job, const std::string& why) {
    const Service& service = *services::Find(m_services, job.service);
    job.question.reset();
    if (!service.AsksFirst()) return Fail(job, why); // the next service would be the same question
    Leave(job, service, why);
}

void Jobs::Answer(std::string_view question, Reply reply, int most) {
    const auto found = std::ranges::find_if(m_jobs, [&](const auto& each) { return each->question && each->question->id == question; });
    if (found == m_jobs.end()) throw std::runtime_error("This question was answered before, or its time is over");
    Job& job = **found;
    if (reply == Reply::No) return Deny(job, std::format("The person said no to {}", services::Find(m_services, job.service)->name));
    if (reply == Reply::Today) {
        if (most < job.count) throw std::runtime_error(std::format("This one alone needs {}", job.count));
        if (const Allowance* before = AllowanceOf(job)) m_allowances.erase(m_allowances.begin() + (before - m_allowances.data()));
        m_allowances.push_back({job.project, job.service, job.work->kind, std::min(most, kMostToday) - job.count, MidnightAfter(m_outside.now())});
    }
    job.allowed.push_back(job.service), job.question.reset();
}

Work Jobs::WorkFor(const Job& job, const Service& service) const {
    Work work = *job.work;
    work.model = m_choices.ModelOf(service, work.kind);
    for (size_t i = 0; i < job.uploaded.size() && i < work.from.size(); ++i) work.from[i].handle = job.uploaded[i];
    return work;
}

void Jobs::Send(Job& job) {
    const Service& service = *services::Find(m_services, job.service);
    if (job.step != Job::Step::Look) job.step = service.upload && job.uploaded.size() < job.work->from.size() ? Job::Step::Upload : Job::Step::Begin;
    WebRequest request;
    switch (job.step) {
    case Job::Step::Upload: request = service.upload(service, job.work->from[job.uploaded.size()]); break;
    case Job::Step::Begin: request = service.begin(service, WorkFor(job, service)); break;
    case Job::Step::Look: request = service.look(service, job.handle); break;
    }
    job.isSending = true, job.wasSent = job.wasSent || job.step == Job::Step::Begin;
    m_outside.keep(); // before it goes out, so that the next host knows that it may have been made
    m_outside.send(service, std::move(request), [this, &job](Outcome outcome) {
        job.isSending = false;
        Take(job, std::move(outcome));
    });
}

void Jobs::Again(Job& job, double seconds) { job.at = m_outside.steady() + seconds; }

void Jobs::Take(Job& job, Outcome outcome) {
    const Service& service = *services::Find(m_services, job.service);
    const bool isLook = job.step == Job::Step::Look;
    switch (outcome.answer) {
    case Answer::Done:
        if (job.step != Job::Step::Upload) return Keep(job, outcome);
        job.uploaded.push_back(std::move(outcome.handle));
        return Again(job, 0);
    case Answer::Working:
        if (!service.look) return Fail(job, std::format("{} did not say how to go on", service.name));
        if (m_outside.now() - job.began > kLongestWork) return Fail(job, std::format("{} took too long", service.name));
        if (!outcome.handle.empty()) job.handle = std::move(outcome.handle);
        job.step = Job::Step::Look, job.silent = 0;
        return Again(job, outcome.until ? std::clamp(static_cast<double>(outcome.until - m_outside.now()), 1.0, kMostLook) : kLookEvery);
    case Answer::Slow: {
        const double rest = outcome.until ? static_cast<double>(std::max<int64_t>(1, outcome.until - m_outside.now())) : kFirstRest * std::pow(2, job.slow);
        if (++job.slow > kMostSlow || job.waited + rest > kMostRest) return Fail(job, WithReason(std::format("{} is at its limit of the moment. Ask again later", service.name), outcome.reason));
        job.waited += rest;
        return Again(job, rest);
    }
    case Answer::Refused: return Fail(job, WithReason(std::format("{} refused it", service.name), outcome.reason));
    case Answer::Empty:
    case Answer::BadKey:
        if (isLook) return Fail(job, WithReason(std::format("{} did not give what it was making", service.name), outcome.reason));
        if (outcome.answer == Answer::Empty && service.IsOfPlan(job.work->kind)) {
            const std::string when = UntilWords(outcome.until, m_outside.now());
            return Leave(job, service, std::format("The plan of {} at {} is at its limit{}{}", m_choices.ModelOf(service, job.work->kind), service.name, when.empty() ? "" : " ", when));
        }
        MarkIt(service, outcome);
        return Leave(job, service, Words(service, outcome.answer == Answer::Empty ? Standing::Empty : Standing::KeyRefused, outcome.until, m_outside.now()));
    case Answer::Broken: break;
    }
    // Looking again costs nothing and makes nothing.
    if (isLook && !outcome.isOver) return ++job.silent < kMostSilent ? Again(job, kLookEvery) : Fail(job, WithReason(std::format("{} stopped answering while it was making it", service.name), outcome.reason));
    if (outcome.mayBeMade && job.step != Job::Step::Upload) return Fail(job, WithReason(std::format("{} failed, and it may have been made and counted there, so it was not asked for again", service.name), outcome.reason));
    if (isLook) job.step = Job::Step::Begin, job.handle.clear(); // nothing goes on there any more
    if (++job.broken == 1) return Again(job, kAfterBroken);
    Leave(job, service, WithReason(std::format("{} {}", service.name, outcome.isOver ? "failed" : "did not answer"), outcome.reason));
}

void Jobs::MarkIt(const Service& service, const Outcome& outcome) {
    const int64_t now = m_outside.now();
    const Standing standing = outcome.answer == Answer::Empty ? Standing::Empty : Standing::KeyRefused;
    if (m_choices.Put(service.id, {outcome.answer, now, outcome.until}, now)) m_outside.tell("service.empty", Words(service, standing, outcome.until, now), service, nullptr);
}

void Jobs::Leave(Job& job, const Service& service, std::string why) {
    if (!job.asked.empty()) return Fail(job, why + ". No other service was used, because this one was asked for by name");
    job.left.push_back({service.id, std::move(why)});
    GoOn(job);
    if (job.state == Job::State::Working) m_outside.tell("service.changed", job.note, *services::Find(m_services, job.service), &job);
}

void Jobs::Keep(Job& job, const Outcome& outcome) {
    const Service& service = *services::Find(m_services, job.service);
    if (!service.IsOfPlan(job.work->kind)) m_choices.TakeMark(service.id); // it has credit after all
    if (IsAnswer(job.work->kind)) {
        // Each decision belongs to its question, so a list that is not whole is none.
        if (job.work->kind == Kind::Judge && Json::parse(outcome.text, nullptr, false).size() != job.work->questions.size()) return Fail(job, std::format("{} did not answer every question", service.name));
        job.state = Job::State::Done, job.ended = m_outside.now(), job.cost = outcome.cost, job.text = outcome.text, job.model = m_choices.ModelOf(service, job.work->kind);
        return m_outside.tell("job.ended", ThingsOf(job), service, &job);
    }
    try {
        for (const Outcome::Result& result : outcome.results)
            if (static_cast<int>(job.files.size()) < job.count) job.files.push_back(m_outside.save(job, result.bytes));
    } catch (const std::exception& wrong) {
        return Fail(job, std::format("{} made it, but the file could not be written: {}", service.name, wrong.what()));
    }
    // The ones that are missing, when a service makes one at a time.
    if (static_cast<int>(job.files.size()) < job.count) return job.step = Job::Step::Begin, job.slow = job.broken = 0, job.waited = 0, Again(job, 0);
    job.state = Job::State::Done, job.ended = m_outside.now(), job.problem.clear(), job.cost = outcome.cost;
    m_outside.tell("job.ended", Joined(job.files, ", "), service, &job);
}

void Jobs::Fail(Job& job, const std::string& problem) {
    const std::string last = job.service.empty() && !job.left.empty() ? job.left.back().service : job.service;
    job.state = Job::State::Failed, job.ended = m_outside.now(), job.problem = problem, job.note.clear(), job.service = last;
    if (const Service* service = services::Find(m_services, last)) m_outside.tell("job.failed", problem, *service, &job);
}

void Jobs::Update() {
    for (size_t i = 0; i < m_jobs.size(); ++i)
        if (Job& job = *m_jobs[i]; job.state == Job::State::Working && !job.isSending && job.at <= m_outside.steady() && !WaitsForPerson(job)) Send(job);
    std::erase_if(m_jobs, [&](const auto& job) { return job->state != Job::State::Working && job->ended < m_outside.now() - (IsAnswer(job->work->kind) ? kAnswerKept : kKept); });
}

Json Jobs::Kept() const {
    Json all = Json::array();
    for (const auto& job : m_jobs) {
        Json& each = all.emplace_back(Json{{"id", job->id}, {"kind", WordsOf(job->work->kind).id}, {"state", job->state == Job::State::Working ? "working" : job->state == Job::State::Done ? "done" : "failed"}, {"count", job->count}, {"project", PathText(job->project)},
                                           {"to", job->to}, {"session", job->session}, {"asked", job->asked}, {"service", job->service}, {"files", job->files}, {"note", job->note}, {"problem", job->problem}, {"cost", job->cost}, {"began", job->began}, {"ended", job->ended}, {"sent", job->wasSent}});
        if (job->state != Job::State::Working) continue; // what was asked for is not kept longer than it is needed
        each["prompt"] = job->work->prompt, each["size"] = job->work->size, each["format"] = job->work->format, each["voice"] = job->work->voice, each["seconds"] = job->work->seconds, each["from"] = job->from;
        if (job->work->kind == Kind::Judge) each["questions"] = job->work->questions, each["options"] = job->work->options, each["levels"] = job->work->levels;
        each["mayBeMade"] = job->isSending && job->step == Job::Step::Begin;
        if (job->step == Job::Step::Look) each["handle"] = job->handle;
        for (const Job::Left& left : job->left) each["left"].push_back({{"service", left.service}, {"why", left.why}});
    }
    return all;
}

void Jobs::Resume(const Json& kept) {
    for (const Json& each : kept) {
        const auto kind = std::ranges::find_if(Kinds(), [&](const KindWords& words) { return each.at("kind") == words.id; });
        if (kind == Kinds().end()) continue; // of a newer editor
        const std::string state = each.at("state");
        const auto files = [&](const char* name) { return each.value(name, std::vector<std::string>()); };
        Job made{.id = each.at("id"), .work = std::make_shared<const Work>(Work{.kind = kind->kind}), .from = files("from"), .count = each.at("count"), .project = PathFrom(each.at("project").get<std::string>()), .to = each.at("to"), .session = each.at("session"), .asked = each.at("asked"),
                 .state = state == "working" ? Job::State::Working : state == "done" ? Job::State::Done : Job::State::Failed, .service = each.at("service"), .files = files("files"), .note = each.at("note"), .problem = each.at("problem"), .cost = each.value("cost", ""),
                 .began = each.at("began"), .ended = each.at("ended"), .handle = each.value("handle", ""), .wasSent = each.value("sent", false)};
        for (const Json& left : each.value("left", Json::array())) made.left.push_back({left.at("service"), left.at("why")});
        Job& job = *m_jobs.emplace_back(std::make_unique<Job>(std::move(made)));
        if (job.state == Job::State::Done && IsAnswer(kind->kind)) job.state = Job::State::Failed, job.problem = "The editor ended after it was answered, and an answer is never on the disk. Ask again";
        if (job.state != Job::State::Working) continue;
        Work work{.kind = kind->kind, .prompt = each.at("prompt"), .size = each.at("size"), .format = each.at("format"), .voice = each.value("voice", ""), .seconds = each.value("seconds", 0.0), .questions = files("questions"), .options = files("options"), .levels = files("levels")};
        const Service* service = services::Find(m_services, job.service);
        if (!service || !service->Can(kind->kind)) Fail(job, "The editor ended while it was being made, and its service is not here any more");
        else if (each.value("mayBeMade", false)) Fail(job, std::format("The editor ended while {} was making it. It may have been made and counted there, so it was not asked for again", service->name));
        else if (!job.handle.empty() && service->look) job.step = Job::Step::Look;
        else try {
            if (IsAnswer(kind->kind)) work.files = m_outside.texts(job);
            else for (const std::string& from : job.from) work.from.push_back(m_outside.picture(job, from));
        } catch (const std::exception& wrong) {
            Fail(job, wrong.what());
        }
        job.work = std::make_shared<const Work>(std::move(work));
        if (job.state == Job::State::Working && job.step == Job::Step::Begin) GoOn(job);
    }
}

const Job* Jobs::Find(std::string_view id) const {
    const auto found = std::ranges::find(m_jobs, id, [](const auto& job) { return std::string_view(job->id); });
    return found == m_jobs.end() ? nullptr : found->get();
}

bool Jobs::IsBusy() const {
    return std::ranges::any_of(m_jobs, [](const auto& job) { return job->state == Job::State::Working; });
}

} // namespace next::services
