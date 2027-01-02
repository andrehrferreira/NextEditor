#include "nexthost/services/press.h"
#include "nexthost/services/project_files.h"
#include "nexthost/services/services.h"
#include "nexthost/services/work_checks.h"
#include "platform/files.h"
#include <algorithm>
#include <format>
#include <stdexcept>

/// What the programs of the developer ask, as jobs like those of a session, and the switch of the person for it.
namespace next::services {
namespace {

/// Of all the programs together, so that they leave room for the sessions.
constexpr size_t kMostOfPrograms = 4;

} // namespace

std::string Services::ServiceFor(const std::string& model) const {
    if (model == "auto") return {};
    std::string names;
    for (const Service& service : m_services) {
        if ((!service.begin && service.lender.empty()) || !service.Can(Kind::Chat)) continue;
        if (model == service.id || (!model.empty() && model == m_choices.ModelOf(service, Kind::Chat))) return service.id;
        names += std::string(", ") + service.id;
    }
    throw std::runtime_error(std::format("The person chooses the models. Write \"auto\" as the model, or the name of a service: {}", names.substr(std::min<size_t>(2, names.size()))));
}

void Services::TakeProgram(HostBase& host, const std::shared_ptr<ProgramRequest>& request) {
    const auto no = [&](int status, const std::string& why) { request->Give({.status = status, .text = why}); };
    if (m_programJobs.size() >= kMostOfPrograms) return no(429, "Four questions of programs wait already. Ask again in a moment");
    int status = 400;
    try {
        const ProgramQuestion& asked = request->question;
        Work work{.kind = Kind::Chat, .messages = asked.messages, .mostWritten = asked.mostWritten};
        std::string words;
        for (const Work::Message& message : work.messages) words += message.text + "\n";
        CheckWords(words);
        Job job{.asked = ServiceFor(asked.model), .isOfProgram = true};
        status = 403;
        job.project = TrustedProject(host.Store("").parent_path().parent_path(), asked.project);
        status = 503;
        CheckRoom();
        job.work = std::make_shared<const Work>(std::move(work));
        m_programJobs.emplace_back(request, m_jobs->Add(std::move(job)).id);
    } catch (const std::exception& wrong) { no(status, wrong.what()); }
}

void Services::AnswerPrograms() {
    std::erase_if(m_programJobs, [&](const auto& each) {
        const auto& [request, id] = each;
        if (request->hasLeft) m_jobs->Drop(id, "The program that asked ended");
        const Job* job = m_jobs->Find(id);
        if (job && job->state == Job::State::Working) return false;
        if (!job || job->state == Job::State::Failed) request->Give({.status = 503, .text = job ? job->problem : "It is not known any more"});
        else request->Give({.text = job->text, .service = Find(m_services, job->service)->name, .model = job->model, .cost = job->cost, .tokensIn = job->tokensIn, .tokensOut = job->tokensOut, .isCut = job->isCut});
        return true;
    });
}

std::vector<HostOperation> Services::OfPrograms() {
    return {
        {"services.programs", "Lets the programs of a project ask the services at the local address, with a token that the window made and sealed, after the person pressed the button. Without a token it takes it back.", R"({"folder": {"type": "string"}, "press": {"type": "string"}, "sealed": {"type": "string"}})", {"folder"}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Window),
         [this](HostBase& host, HostCall& call) -> std::optional<Json> {
             std::string folder = call.Get<std::string>("folder", "");
             const Json known = m_programs.State()["projects"];
             if (const auto same = std::ranges::find_if(known, [&](const Json& each) { return IsSameProject(PathFrom(each.get<std::string>()), PathFrom(folder)); }); same != known.end()) folder = *same;
             if (!call.Has("sealed")) {
                 m_programs.Forget(folder);
                 for (const auto& [request, id] : m_programJobs)
                     if (IsSameProject(PathFrom(request->question.project), PathFrom(folder))) m_jobs->Drop(id, "The person does not let the programs of this project ask any more");
                 host.Log(LogLevel::Info, "services", "The programs of a project may not ask any more");
                 return Changed(host);
             }
             if (!call.take) call.take = AskForPress(host, call, "Only the person lets programs ask, with the button of the page AI Services");
             if (call.take().is_null()) return std::nullopt;
             m_programs.Allow(PathText(TrustedProject(host.Store("").parent_path().parent_path(), folder)), call.Get<std::string>("sealed", ""));
             host.Log(LogLevel::Info, "services", "The programs of a project may ask, with a new token");
             return Changed(host);
         }, true},
    };
}

std::vector<HostOperation> Services::OfOwnScript() {
    return {
        {"services.own", "Names the script of the person that makes 3D models on this computer, after they pressed the button. Without an entry it is turned off, and what it makes ends.", R"({"press": {"type": "string"}, "entry": {"type": "object"}})", {"press"}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Window),
         [this](HostBase& host, HostCall& call) -> std::optional<Json> {
             std::optional<own::Entry> entry;
             if (call.Has("entry")) {
                 entry = own::EntryFrom(call.Get<Json>("entry", {}));
                 if (entry->minutes < 1) throw std::runtime_error("The minutes go from 1 to 600");
                 own::CheckThere(*entry);
             }
             if (!call.take) call.take = AskForPress(host, call, "Only the person names a program that runs by itself, with the button of the page AI Services");
             if (call.take().is_null()) return std::nullopt;
             const bool isOn = entry.has_value();
             m_own.Set(std::move(entry));
             if (!isOn)
                 for (const auto& job : m_jobs->All())
                     if (job->state == Job::State::Working && job->service == own::kService) m_jobs->Drop(job->id, "The person turned Our 3D off");
             host.Log(LogLevel::Info, "services", isOn ? "The person named their 3D script" : "The person turned their 3D script off");
             return Changed(host);
         }, true},
    };
}

std::vector<HostOperation> Services::OfCeiling() {
    return {
        {"services.limit", "The most that the editor may use of a service in a week, for a kind of work or for dollars, after the person pressed the button. Without \"most\" there is no limit.", R"({"service": {"type": "string"}, "kind": {"type": "string"}, "most": {"type": "number"}, "press": {"type": "string"}})", {"service", "kind"}, RemoteEffect::Changes, static_cast<HostRoles>(HostRole::Window),
         [this](HostBase& host, HostCall& call) -> std::optional<Json> {
             const Service& service = Named(call);
             const std::string kind = call.Get<std::string>("kind", "");
             const double most = call.Has("most") ? call.Get<double>("most", 0) : -1;
             if (service.isOwn || (kind == kDollars ? !service.tellsDollars : std::ranges::none_of(service.ready, [&](Kind each) { return kind == WordsOf(each).id; }))) throw std::runtime_error(std::format("{} has nothing like that to limit", service.name));
             if (call.Has("most") && most < 0) throw std::runtime_error("A limit is not below 0");
             if (!call.take) call.take = AskForPress(host, call, "Only the person sets what may be used in a week, with the button of the page AI Services");
             if (call.take().is_null()) return std::nullopt;
             m_ceiling.SetLimit(service.id, kind, most);
             m_used = m_ceiling.State(std::time(nullptr));
             host.Log(LogLevel::Info, "services", std::format("The person {} the limit of a week of {} for {}", most < 0 ? "took away" : "set", service.id, kind));
             return Changed(host);
         }, true},
    };
}

} // namespace next::services
