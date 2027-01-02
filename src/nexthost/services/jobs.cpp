#include "nexthost/services/jobs.h"
#include "nexthost/lend/desk.h"
#include "nexthost/services/project_files.h"
#include "nexthost/services/questions.h"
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
constexpr double kLookEvery = 5, kMostLook = 30, kLookAtOwn = 1;
constexpr int kMostSilent = 12;
constexpr int64_t kLongestWork = 2 * 3600;
/// Jobs that ended stay for whoever asks.
constexpr int64_t kKept = 3600;
/// The same for answers, of which there can be hundreds: whoever asked has them by then.
constexpr int64_t kAnswerKept = 600;
/// The one for a program, which has it by then.
constexpr int64_t kProgramKept = 60;
/// Seconds that the person has to answer a question. After them it is a no.
constexpr int64_t kWaitsForAnswer = 600;
constexpr int64_t kHour = 3600;
constexpr int kMostToday = 1000;

int64_t MidnightAfter(int64_t now) {
    const std::time_t seconds = now;
    std::tm day{};
#ifdef _WIN32
    localtime_s(&day, &seconds);
#else
    localtime_r(&seconds, &day);
#endif
    day.tm_hour = 24, day.tm_min = day.tm_sec = 0, day.tm_isdst = -1;
    return std::mktime(&day);
}

std::string Joined(const std::vector<std::string>& parts, const char* between) {
    std::string text;
    for (const std::string& part : parts) text += (text.empty() ? "" : between) + part;
    return text;
}

/// The most that is still to be made of it: things, tokens or decisions.
double MostLeft(const Job& job) { return MostOf(*job.work, std::max<size_t>(job.count, job.files.size()) - job.files.size()); }

std::string WithReason(const std::string& what, const std::string& reason) { return reason.empty() ? what : what + ": " + reason; }

} // namespace

std::string Jobs::WhyNot(const Job& job, const Service& service) const {
    const int64_t now = m_outside.now();
    const Standing standing = m_choices.Of(service, job.work->kind, m_outside.hasKey(service), now);
    const std::optional<Mark> mark = m_choices.MarkOf(service.id, now);
    // Who lends knows better than "not set up", such as that the PC is off.
    if (service.isOwn && m_outside.whyNot && (standing == Standing::Ready || (standing == Standing::NotSetUp && service.isOfTeam))) return m_outside.whyNot(service, job);
    // Nobody knows when some credits come back, so the next one who asks finds out.
    if (standing != Standing::Ready && (standing != Standing::Empty || mark->until)) return Words(service, standing, mark ? mark->until : 0, now);
    if (service.isOwn) return Words(service, Standing::NotSetUp, 0, now);
    if (const size_t pictures = job.work->from.size(); pictures > service.mostPictures) return std::format("{} does not take {} pictures to start from", service.name, pictures);
    return WhyOver(job, service);
}

std::string Jobs::WhyOver(const Job& job, const Service& service) const {
    return m_outside.ceiling && !service.isOwn ? m_outside.ceiling->WhyNot(service.id, service.name, WordsOf(job.work->kind).id, MostLeft(job), m_outside.now()) : "";
}

void Jobs::Settle(Job& job, const Outcome* done) {
    if (!job.held) return;
    Amount used = job.held.most;
    if (done && IsAnswer(job.work->kind)) {
        if (const auto tokens = static_cast<double>(done->tokensIn + done->tokensOut); job.work->kind == Kind::Chat && tokens > 0) used.things = tokens;
        if (done->dollars >= 0) used.dollars = done->dollars;
    } else if (!done && !job.mayBeMade) used = {.things = IsAnswer(job.work->kind) ? 0.0 : std::max(0.0, used.things - MostLeft(job))};
    job.mayBeMade = false;
    job.used += used.things;
    m_outside.ceiling->Settle(job.held, used);
}

Job& Jobs::Add(Job job) {
    if (!job.asked.empty()) {
        const Service* service = services::Find(m_services, job.asked);
        if (!service || !std::ranges::contains(service->kinds, job.work->kind)) throw std::runtime_error(std::format("There is no service {} for this. Ask for services to see them", job.asked));
        if (const std::string why = WhyNot(job, *service); !why.empty()) throw std::runtime_error(why + ". No other service was used, because this one was asked for by name");
    } else {
        std::vector<std::string> reasons;
        const bool isPossible = std::ranges::any_of(m_choices.Order(m_services, job.work->kind), [&](const std::string& id) {
            const std::string why = WhyNot(job, *services::Find(m_services, id));
            if (!why.empty() && why != lend::kNobodyLends) reasons.push_back(why); // who has no team reads nothing of it
            return why.empty();
        });
        if (!isPossible) throw std::runtime_error("No service can make it now: " + Joined(reasons, "; ") + ". The person sets them in the page AI Services");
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
    // One that was lent and is not any more is in no order, and why it did not make it is still to be said.
    for (const Job::Left& left : job.left)
        if (!std::ranges::contains(order, left.service)) reasons.push_back(left.why);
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
        // What was never set up is nothing that the person has to hear about each time. That a lender is off, or its limit reached, is.
        if (const Standing standing = m_choices.Of(service, job.work->kind, m_outside.hasKey(service), m_outside.now()); standing == Standing::Empty || standing == Standing::KeyRefused || (standing != Standing::Off && !service.lender.empty()) || (standing == Standing::Ready && (service.isOfTeam || !WhyOver(job, service).empty()))) reasons.push_back(why);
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
    if (m_outside.asksNobody) return {};
    const Service& service = *services::Find(m_services, job.service);
    if (service.isOwn || std::ranges::contains(job.allowed, job.service)) return {};
    if (service.isPaidByUse) return std::format("{} is paid by use: each request costs money", service.name);
    if (service.AsksFirst()) return std::format("{} takes credit that was bought before", service.name);
    const KindWords& words = WordsOf(job.work->kind);
    if (!words.mostInHour || job.wasSent || !job.allowed.empty()) return {};
    int made = 0;
    const auto costs = [&](const Job& each) { const Service* by = services::Find(m_services, each.service); return !by || !by->isOwn; };
    for (const auto& each : m_jobs)
        if (each->wasSent && costs(*each) && each->work->kind == job.work->kind && each->began > m_outside.now() - kHour && IsSameProject(each->project, job.project)) made += each->count;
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
    if (service.isOwn) {
        const bool isLook = job.step == Job::Step::Look;
        if (!isLook) m_outside.keep(); // so that its number is never given again
        job.wasSent = true;
        return Take(job, isLook ? m_outside.look(job) : m_outside.begin(job));
    }
    if (job.step != Job::Step::Look) job.step = service.upload && job.uploaded.size() < job.work->from.size() ? Job::Step::Upload : Job::Step::Begin;
    if (m_outside.ceiling && !job.held && job.step != Job::Step::Look)
        if (const std::string why = m_outside.ceiling->Take(service.id, service.name, WordsOf(job.work->kind).id, MostLeft(job), m_outside.now(), job.held); !why.empty()) return Leave(job, service, why);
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
    job.progress = std::move(outcome.progress);
    if (!service.lender.empty() && outcome.answer == Answer::Empty) {
        // The person who lends it said no, so nothing was made or paid. The next service begins as if this one was never asked.
        job.handle.clear(), job.mayBeMade = false, job.began = m_outside.now();
        job.wasSent = !std::ranges::all_of(job.left, [&](const Job::Left& left) { const Service* each = services::Find(m_services, left.service); return each && !each->lender.empty(); });
        return Leave(job, service, WithReason(std::format("{} did not take it", service.name), outcome.reason));
    }
    if (service.isOwn && outcome.answer != Answer::Done && outcome.answer != Answer::Working) {
        // Never on to another service: the next one gets the pictures and costs money, and nobody asked for that.
        for (Outcome::Result& result : outcome.results) job.files.push_back(std::move(result.file));
        return Fail(job, WithReason(std::format("{} did not make it, and no other service was asked", service.name), outcome.reason));
    }
    switch (outcome.answer) {
    case Answer::Done:
        if (job.step != Job::Step::Upload) return Keep(job, outcome);
        job.uploaded.push_back(std::move(outcome.handle));
        return Again(job, 0);
    case Answer::Working:
        if (!service.look && !service.isOwn) return Fail(job, std::format("{} did not say how to go on", service.name));
        if (!service.isOwn && m_outside.now() - job.began > kLongestWork) return Fail(job, std::format("{} took too long", service.name));
        job.mayBeMade = true;
        if (!outcome.handle.empty()) job.handle = std::move(outcome.handle);
        job.step = Job::Step::Look, job.silent = 0;
        if (service.isOwn) return Again(job, kLookAtOwn);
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
    job.mayBeMade = job.mayBeMade || (outcome.mayBeMade && job.step != Job::Step::Upload);
    if (outcome.mayBeMade && job.step != Job::Step::Upload) return Fail(job, WithReason(std::format("{} failed, and it may have been made and counted there, so it was not asked for again", service.name), outcome.reason));
    if (isLook) Settle(job), job.step = Job::Step::Begin, job.handle.clear(); // nothing goes on there any more
    if (++job.broken == 1) return Again(job, kAfterBroken);
    Leave(job, service, WithReason(std::format("{} {}", service.name, outcome.isOver ? "failed" : "did not answer"), outcome.reason));
}

void Jobs::MarkIt(const Service& service, const Outcome& outcome) {
    const int64_t now = m_outside.now();
    const Standing standing = outcome.answer == Answer::Empty ? Standing::Empty : Standing::KeyRefused;
    if (m_choices.Put(service.id, {outcome.answer, now, outcome.until}, now)) m_outside.tell("service.empty", Words(service, standing, outcome.until, now), service, nullptr);
}

void Jobs::Leave(Job& job, const Service& service, const std::string& why) {
    job.left.push_back({service.id, why});
    if (!job.asked.empty()) return Fail(job, why + ". No other service was used, because this one was asked for by name");
    Settle(job);
    GoOn(job);
    if (job.state == Job::State::Working) m_outside.tell("service.changed", job.note, *services::Find(m_services, job.service), &job);
}

void Jobs::Keep(Job& job, const Outcome& outcome) {
    const Service& service = *services::Find(m_services, job.service);
    if (!service.IsOfPlan(job.work->kind)) m_choices.TakeMark(service.id); // it has credit after all
    if (IsAnswer(job.work->kind)) Settle(job, &outcome);
    else job.mayBeMade = false; // one of them is there, and Fail knows how many
    if (service.isOwn && !job.note.contains(outcome.note)) job.note += (job.note.empty() ? "" : ". ") + outcome.note;
    job.model = outcome.model.empty() ? m_choices.ModelOf(service, job.work->kind) : outcome.model;
    if (IsAnswer(job.work->kind)) {
        // Each decision belongs to its question, so a list that is not whole is none.
        if (job.work->kind == Kind::Judge && Json::parse(outcome.text, nullptr, false).size() != job.work->questions.size()) return Fail(job, std::format("{} did not answer every question", service.name));
        job.state = Job::State::Done, job.ended = m_outside.now(), job.cost = outcome.cost, job.text = outcome.text;
        job.tokensIn = outcome.tokensIn, job.tokensOut = outcome.tokensOut, job.isCut = outcome.isCut;
        if (job.isOfProgram) return;
        return m_outside.tell("job.ended", ThingsOf(job), service, &job);
    }
    if (service.isOwn && service.lender.empty()) {
        for (const Outcome::Result& result : outcome.results) job.files.push_back(result.file);
        if (++job.made < job.count) return job.handle.clear(), job.step = Job::Step::Begin, Again(job, 0);
    } else try {
        for (const Outcome::Result& result : outcome.results)
            if (static_cast<int>(job.files.size()) < job.count) job.files.push_back(m_outside.save(job, result.bytes));
    } catch (const std::exception& wrong) {
        job.mayBeMade = true;
        return Fail(job, std::format("{} made it, but the file could not be written: {}", service.name, wrong.what()));
    }
    job.wasCut = false; // what comes after this is new
    // The ones that are missing, when a service makes one at a time.
    if (!service.isOwn && static_cast<int>(job.files.size()) < job.count) return job.step = Job::Step::Begin, job.slow = job.broken = 0, job.waited = 0, Again(job, 0);
    // Who lends made all that there is of it with one request, and a second one would be paid again.
    if (!service.lender.empty() && static_cast<int>(job.files.size()) < job.count) job.note += std::format(". {} of {} were made", job.files.size(), job.count);
    Settle(job, &outcome);
    job.state = Job::State::Done, job.ended = m_outside.now(), job.problem.clear(), job.cost = outcome.cost;
    m_outside.tell("job.ended", Joined(job.files, ", "), service, &job);
}

void Jobs::Fail(Job& job, const std::string& problem) {
    Settle(job);
    const std::string last = job.service.empty() && !job.left.empty() ? job.left.back().service : job.service;
    job.state = Job::State::Failed, job.ended = m_outside.now(), job.problem = problem, job.note.clear(), job.service = last;
    if (job.isOfProgram) return;
    if (const Service* service = services::Find(m_services, last)) m_outside.tell("job.failed", problem, *service, &job);
}

void Jobs::Drop(std::string_view id, const std::string& why) {
    for (const auto& job : m_jobs)
        if (job->id == id && job->state == Job::State::Working && !job->isSending) return job->question.reset(), Fail(*job, why);
}

void Jobs::Update() {
    for (size_t i = 0; i < m_jobs.size(); ++i)
        if (Job& job = *m_jobs[i]; job.state == Job::State::Working && !job.isSending && job.at <= m_outside.steady() && !WaitsForPerson(job)) Send(job);
    std::erase_if(m_jobs, [&](const auto& job) { return job->state != Job::State::Working && job->ended < m_outside.now() - (job->isOfProgram ? kProgramKept : IsAnswer(job->work->kind) ? kAnswerKept : kKept); });
}

Json Jobs::Kept() const {
    Json all = Json::array();
    for (const auto& job : m_jobs) {
        if (job->isOfProgram) continue;
        Json& each = all.emplace_back(Json{{"id", job->id}, {"kind", WordsOf(job->work->kind).id}, {"state", job->state == Job::State::Working ? "working" : job->state == Job::State::Done ? "done" : "failed"}, {"count", job->count}, {"project", PathText(job->project)},
                                           {"to", job->to}, {"session", job->session}, {"asked", job->asked}, {"service", job->service}, {"files", job->files}, {"note", job->note}, {"problem", job->problem}, {"cost", job->cost}, {"began", job->began}, {"ended", job->ended}, {"sent", job->wasSent}});
        if (const Service* service = services::Find(m_services, job->service); service && !service->lender.empty()) each["serviceName"] = service->name, each["lender"] = service->lender;
        if (job->state != Job::State::Working) continue; // what was asked for is not kept longer than it is needed
        each["prompt"] = job->work->prompt, each["size"] = job->work->size, each["format"] = job->work->format, each["voice"] = job->work->voice, each["seconds"] = job->work->seconds, each["from"] = job->from;
        each["made"] = job->made;
        if (job->used) each["used"] = job->used;
        if (job->held) each["held"] = {{"service", job->held.service}, {"week", job->held.week}, {"things", job->held.most.things}, {"dollars", job->held.most.dollars}};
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
        Job made{.id = each.at("id"), .work = std::make_shared<const Work>(Work{.kind = kind->kind}), .from = files("from"), .count = each.at("count"), .made = each.value("made", 0), .project = PathFrom(each.at("project").get<std::string>()), .to = each.at("to"), .session = each.at("session"), .asked = each.at("asked"),
                 .state = state == "working" ? Job::State::Working : state == "done" ? Job::State::Done : Job::State::Failed, .service = each.at("service"), .files = files("files"), .note = each.at("note"), .problem = each.at("problem"), .cost = each.value("cost", ""),
                 .began = each.at("began"), .ended = each.at("ended"), .handle = each.value("handle", ""), .wasSent = each.value("sent", false), .used = each.value("used", 0.0)};
        for (const Json& left : each.value("left", Json::array())) made.left.push_back({left.at("service"), left.at("why")});
        Job& job = *m_jobs.emplace_back(std::make_unique<Job>(std::move(made)));
        if (job.state == Job::State::Done && IsAnswer(kind->kind)) job.state = Job::State::Failed, job.problem = "The editor ended after it was answered, and an answer is never on the disk. Ask again";
        if (job.state != Job::State::Working) continue;
        if (const Json held = each.value("held", Json()); held.is_object() && m_outside.ceiling) job.held = {held.at("service"), kind->id, held.at("week"), {held.at("things"), held.at("dollars")}};
        job.mayBeMade = each.value("mayBeMade", false) || !job.handle.empty();
        Work work{.kind = kind->kind, .prompt = each.at("prompt"), .size = each.at("size"), .format = each.at("format"), .voice = each.value("voice", ""), .seconds = each.value("seconds", 0.0), .questions = files("questions"), .options = files("options"), .levels = files("levels")};
        const Service* service = services::Find(m_services, job.service);
        if (!service || !service->Can(kind->kind)) Fail(job, "The editor ended while it was being made, and its service is not here any more");
        else if (service->isOwn && !service->isOfTeam && job.handle.empty() && !m_outside.hasKey(*service)) Fail(job, std::format("The person turned {} off", service->name));
        else if (each.value("mayBeMade", false)) Fail(job, std::format("The editor ended while {} was making it. It may have been made and counted there, so it was not asked for again", service->name));
        else if (!job.handle.empty() && (service->look || service->isOwn)) job.step = Job::Step::Look, job.wasCut = true;
        else try {
            if (IsAnswer(kind->kind)) work.files = m_outside.texts(job);
            else for (const std::string& from : job.from) work.from.push_back(m_outside.picture(job, from));
        } catch (const std::exception& wrong) {
            Fail(job, wrong.what());
        }
        job.work = std::make_shared<const Work>(std::move(work));
        if (job.state == Job::State::Working && job.step == Job::Step::Begin && !service->isOwn) Settle(job), GoOn(job); // the script says itself if it cannot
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
