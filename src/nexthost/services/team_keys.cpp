#include "nexthost/services/team_keys.h"
#include "nexthost/lend/checks.h"
#include "nexthost/lend/their_services.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/lent_work.h"
#include "nexthost/services/questions.h"
#include "platform/files.h"
#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace next::services {
namespace {

/// Of the name of a PC, in the id of its services.
constexpr size_t kOfPc = 16;
constexpr double kMostTokens = 1e9;

/// Another one for each service that a job goes to, so that it never takes the answer of the one before for its own.
std::string NameOf(const Job& job) { return std::format("{}-{}", job.id, job.service); }

/// As in Uses, such as "openai:image".
std::string KindAt(const Service& service, Kind kind) {
    const std::string_view id = service.id;
    return std::format("{}:{}", id.substr(0, id.find('@')), WordsOf(kind).id);
}

/// How many files are still to be made.
int CountOf(const Job& job) { return std::max(1, job.count - static_cast<int>(job.files.size())); }
double MostFor(const Job& job) { return MostOf(*job.work, static_cast<size_t>(CountOf(job))); }

/// Something was made there, or may have been, so nobody else is asked.
Outcome MayBeMade(std::string reason) { return {.answer = Answer::Refused, .reason = std::move(reason)}; }

/// One that is an answer to a question of this kind, and nothing else: it goes to a session.
bool IsDecision(const Json& each, const Work& work) {
    if (each.is_null()) return true; // one that the service did not decide
    const bool isYesNo = work.options.empty() && work.levels.empty();
    if (!lend::HasOnly(each, {"answer", isYesNo ? "yes" : "confidence"}) || !each[isYesNo ? "yes" : "confidence"].is_number()) return false;
    const Json& answer = each["answer"];
    return isYesNo ? answer == "yes" || answer == "no" : work.options.empty() ? answer.is_number() : answer.is_string() && std::ranges::contains(work.options, answer.get_ref<const std::string&>());
}

/// Reads the answer of another PC, which can be anything. Nothing when it is not one.
std::optional<Outcome> ReadAnswer(const std::string& bytes, const Work& work) {
    const Json json = Json::parse(bytes, nullptr, false);
    if (!lend::HasOnly(json, {"text", "tokensIn", "tokensOut", "isCut"}) || !json["text"].is_string() || !lend::IsCount(json["tokensIn"], kMostTokens) || !lend::IsCount(json["tokensOut"], kMostTokens) || !json["isCut"].is_boolean()) return {};
    Outcome outcome{.answer = Answer::Done, .text = json["text"], .tokensIn = json["tokensIn"], .tokensOut = json["tokensOut"], .isCut = json["isCut"]};
    if (work.kind != Kind::Judge) return outcome;
    const Json all = Json::parse(outcome.text, nullptr, false);
    if (!all.is_array() || !std::ranges::all_of(all, [&](const Json& each) { return IsDecision(each, work); })) return {};
    return outcome;
}

} // namespace

const char* TeamKeys::Text(const std::string& text) {
    const auto known = std::ranges::find(m_texts, text);
    return (known == m_texts.end() ? m_texts.emplace_back(text) : *known).c_str();
}

Service& TeamKeys::Put(ServiceList& services, const std::string& id, const std::string& name, const std::string& lender) {
    const auto found = std::ranges::find_if(services, [&](const Service& each) { return id == each.id; });
    Service& service = found != services.end() ? *found : services.emplace_back(Service{.id = Text(id), .name = Text(name), .kinds = {}, .isOwn = true, .isOfTeam = true});
    if (name != service.name) service.name = Text(name);
    service.lender = lender;
    service.whyNotModel = [](Kind, const std::string&) { return std::string("The person who lends it chooses the model"); };
    return service;
}

void TeamKeys::Look(ServiceList& services) {
    const Json all = m_team.Borrower() ? m_team.Borrower()->Services() : Json::array();
    std::map<std::string, std::vector<Kind>> kinds;
    for (const Json& each : all) {
        const std::string pc = each["id"], service = each["service"], person = each["person"];
        const bool isOfTwo = std::ranges::any_of(all, [&](const Json& other) { return other["person"] == person && other["service"] == service && other["id"] != pc; });
        std::string name = std::format("{} of {}", each["serviceName"].get<std::string>(), each["name"].get<std::string>());
        if (isOfTwo) name += " on " + each["pc"].get<std::string>();
        const Service& put = Put(services, std::format("{}@{}", service, pc.substr(0, kOfPc)), name, pc);
        kinds[put.id].push_back(lend::ServiceKindOf(each["kind"]).words->kind);
    }
    for (Service& service : services)
        if (!service.lender.empty()) service.kinds = service.ready = kinds[service.id];
}

void TeamKeys::Know(ServiceList& services, const Json& kept) {
    for (const Json& each : kept) {
        const std::string id = each.at("service"), lender = each.value("lender", "");
        const auto kind = std::ranges::find_if(Kinds(), [&](const KindWords& words) { return each.at("kind") == words.id; });
        if (lender.empty() || !id.contains('@') || kind == Kinds().end()) continue;
        Service& service = Put(services, id, each.value("serviceName", id), lender);
        if (!service.Can(kind->kind)) service.kinds.push_back(kind->kind), service.ready = service.kinds;
    }
}

bool TeamKeys::Lends(const Service& service) const {
    if (!m_team.Borrower()) return false;
    const Json all = m_team.Borrower()->Services();
    return std::ranges::any_of(all, [&](const Json& each) { return each["id"] == service.lender && each["isOn"].get<bool>(); });
}

std::string TeamKeys::WhyNot(const Service& service, const Job& job) const {
    if (!m_team.Borrower()) return "The network of the team is off";
    size_t largest = 0;
    for (const Work::Picture& picture : job.work->from) largest = std::max(largest, picture.bytes.size());
    return m_team.Borrower()->WhyNotAskKey(service.lender, KindAt(service, job.work->kind), MostFor(job), job.work->from.size(), largest);
}

std::string TeamKeys::WhyNot(const Service& service, Kind kind) const {
    return m_team.Borrower() ? m_team.Borrower()->WhyNotAskKey(service.lender, KindAt(service, kind), 1, 0, 0) : "The network of the team is off";
}

Json TeamKeys::StateOf(const Service& service) const {
    Json state = Json::object();
    const Json all = m_team.Borrower() ? m_team.Borrower()->Services() : Json::array();
    for (const Kind kind : service.kinds) {
        const auto found = std::ranges::find_if(all, [&](const Json& each) { return each["id"] == service.lender && each["kind"] == KindAt(service, kind); });
        if (found != all.end()) state[WordsOf(kind).id] = {{"day", (*found)["day"]}, {"week", (*found)["week"]}, {"unit", (*found)["unit"]}, {"isOn", (*found)["isOn"]}, {"person", (*found)["name"]}, {"why", WhyNot(service, kind)}};
    }
    return state;
}

Outcome TeamKeys::Begin(const Service& service, const Job& job) {
    const auto no = [](std::string why) { return Outcome{.answer = Answer::Empty, .reason = std::move(why)}; };
    if (!m_team.Borrower()) return no("The network of the team is off");
    const std::string name = NameOf(job);
    if (m_team.Borrower()->LookAt(name).state == lend::Asked::State::None) try {
        std::vector<lend::Picture> pictures;
        for (const Work::Picture& picture : job.work->from) pictures.push_back({picture.type, picture.bytes});
        if (std::string why = m_team.Borrower()->AskKey(name, service.lender, KindAt(service, job.work->kind), MostFor(job), pictures, WriteWork(*job.work, CountOf(job))); !why.empty()) return no(std::move(why));
    } catch (const std::exception& wrong) {
        return no(wrong.what());
    }
    Outcome outcome = LookAt(service, job);
    outcome.handle = name;
    return outcome;
}

Outcome TeamKeys::LookAt(const Service& service, const Job& job) const {
    using State = lend::Asked::State;
    const lend::Asked asked = m_team.Borrower() ? m_team.Borrower()->LookAt(NameOf(job)) : lend::Asked();
    switch (asked.state) {
    case State::None: return MayBeMade("What was asked of the team is gone, and it was not asked for again");
    case State::Failed: return asked.isNotMade ? Outcome{.answer = Answer::Empty, .reason = asked.why} : MayBeMade(asked.why);
    case State::Works: return {.answer = Answer::Working, .progress = asked.progress};
    case State::Made: break;
    }
    Outcome outcome{.answer = Answer::Done};
    try {
        for (const lend::LentRun::File& file : asked.files) {
            std::string bytes = ReadFile(file.path);
            if (IsAnswer(job.work->kind)) {
                std::optional<Outcome> answer = ReadAnswer(bytes, *job.work);
                if (!answer) return MayBeMade(std::format("{} gave something that is no answer", asked.pc));
                outcome = std::move(*answer);
            } else if (!Makes(job.work->kind, FormatOf(bytes))) return MayBeMade(std::format("{} gave a file that is not {}", asked.pc, ThingOf(job.work->kind)));
            else outcome.results.push_back({.bytes = std::move(bytes)});
        }
    } catch (const std::exception& wrong) {
        return MayBeMade(std::format("What {} made cannot be read: {}", asked.pc, wrong.what()));
    }
    outcome.note = std::format("Made by {}", service.name), outcome.model = asked.model;
    return outcome;
}

std::set<std::string> TeamKeys::Wanted(const std::vector<std::unique_ptr<Job>>& jobs) {
    std::set<std::string> wanted;
    for (const auto& job : jobs)
        if (job->state == Job::State::Working && job->service.contains('@')) wanted.insert(NameOf(*job));
    return wanted;
}

} // namespace next::services
