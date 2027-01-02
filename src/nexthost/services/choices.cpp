#include "nexthost/services/choices.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include <algorithm>
#include <ctime>
#include <format>
#include <iterator>
#include <stdexcept>

namespace next::services {

const char* NameOf(Standing standing) {
    switch (standing) {
    case Standing::Ready: return "ready";
    case Standing::NotBuilt: return "not here yet";
    case Standing::Off: return "off";
    case Standing::NoKey: return "no key";
    case Standing::KeyRefused: return "key refused";
    case Standing::NotSetUp: return "not set up";
    case Standing::Empty: break;
    }
    return "no credit";
}

std::string UntilWords(int64_t until, int64_t now) {
    if (!until) return {};
    const auto local = [](int64_t time) {
        const std::time_t seconds = time;
        std::tm parts{};
#ifdef _WIN32
        localtime_s(&parts, &seconds);
#else
        localtime_r(&seconds, &parts);
#endif
        return parts;
    };
    const std::tm then = local(until), today = local(now);
    if (then.tm_yday == today.tm_yday && then.tm_year == today.tm_year) return std::format("until {:02}:{:02}", then.tm_hour, then.tm_min);
    return std::format("until {}-{:02}-{:02} {:02}:{:02}", then.tm_year + 1900, then.tm_mon + 1, then.tm_mday, then.tm_hour, then.tm_min);
}

// ─── The file ───────────────────────────────────────────────────────────────

std::string Choices::Read(const std::filesystem::path& file) {
    m_file = file;
    std::error_code problem;
    if (!std::filesystem::exists(file, problem)) return {};
    try {
        const Json state = Json::parse(ReadFile(file));
        std::map<std::string, Choice> services;
        for (const auto& [id, each] : state.value("services", Json::object()).items()) {
            Choice& choice = services[id];
            choice.isOn = each.value("isOn", true);
            choice.models = each.value("models", std::map<std::string, std::string>());
            if (const Json mark = each.value("mark", Json()); mark.is_object()) choice.mark = Mark{mark.at("kind") == "key refused" ? Answer::BadKey : Answer::Empty, mark.at("since").get<int64_t>(), mark.value("until", int64_t{0})};
        }
        m_order = state.value("order", std::map<std::string, std::vector<std::string>>());
        m_lastJob = state.value("lastJob", 0LL);
        m_services = std::move(services);
    } catch (const std::exception&) {
        return "What was chosen for the services cannot be read, so they are as at the beginning";
    }
    return {};
}

std::string Choices::Write() {
    if (!m_hasChanged) return {};
    m_hasChanged = false;
    Json services = Json::object();
    for (const auto& [id, choice] : m_services) {
        Json& each = services[id] = {{"isOn", choice.isOn}};
        if (!choice.models.empty()) each["models"] = choice.models;
        if (choice.mark) each["mark"] = {{"kind", choice.mark->answer == Answer::BadKey ? "key refused" : "no credit"}, {"since", choice.mark->since}, {"until", choice.mark->until}};
    }
    return WriteWhole(m_file, JsonText({{"order", m_order}, {"services", std::move(services)}, {"lastJob", m_lastJob}}));
}

// ─── What the person chose ──────────────────────────────────────────────────

std::vector<std::string> Choices::Order(const ServiceList& services, Kind kind) const {
    const KindWords& words = WordsOf(kind);
    std::vector<std::string> order;
    const auto add = [&](const std::string& id) {
        const Service* service = Find(services, id);
        if (service && std::ranges::contains(service->kinds, kind) && !std::ranges::contains(order, id)) order.push_back(id);
    };
    if (const auto chosen = m_order.find(words.id); chosen != m_order.end()) std::ranges::for_each(chosen->second, add);
    const size_t seen = order.size();
    std::ranges::for_each(words.order, add);
    for (const Service& service : services) add(service.id);
    if (!seen) return order;
    const auto team = std::find_if(order.begin() + static_cast<std::ptrdiff_t>(seen), order.end(), [&](const std::string& id) { return Find(services, id)->isOfTeam && Find(services, id)->lender.empty(); });
    const auto own = std::ranges::find_if(order, [&](const std::string& id) { return Find(services, id)->isOwn && !Find(services, id)->isOfTeam; });
    if (team != order.end() && own < team) std::rotate(own + 1, team, team + 1);
    return order;
}

void Choices::SetOrder(const ServiceList& services, Kind kind, const std::vector<std::string>& order) {
    for (const std::string& id : order) {
        const Service* service = Find(services, id);
        if (!service || !std::ranges::contains(service->kinds, kind)) throw std::runtime_error(std::format("{} is not a service for {}", id, WordsOf(kind).id));
    }
    m_order[WordsOf(kind).id] = order;
    m_hasChanged = true;
}

bool Choices::IsOn(const std::string& service) const {
    const auto choice = m_services.find(service);
    return choice == m_services.end() || choice->second.isOn;
}

void Choices::Turn(const std::string& service, bool isOn) { m_services[service].isOn = isOn, m_hasChanged = true; }

std::string Choices::ModelOf(const Service& service, Kind kind) const {
    if (const auto choice = m_services.find(service.id); choice != m_services.end())
        if (const auto model = choice->second.models.find(WordsOf(kind).id); model != choice->second.models.end()) return model->second;
    const auto standard = service.models.find(kind);
    return standard == service.models.end() ? "" : standard->second;
}

void Choices::SetModel(const std::string& service, Kind kind, const std::string& model) {
    if (model.empty()) m_services[service].models.erase(WordsOf(kind).id);
    else m_services[service].models[WordsOf(kind).id] = model;
    m_hasChanged = true;
}

// ─── What the host learned ──────────────────────────────────────────────────

std::optional<Mark> Choices::MarkOf(const std::string& service, int64_t now) const {
    const auto choice = m_services.find(service);
    if (choice == m_services.end() || !choice->second.mark || (choice->second.mark->until && choice->second.mark->until <= now)) return std::nullopt;
    return choice->second.mark;
}

bool Choices::Put(const std::string& service, const Mark& mark, int64_t now) {
    const std::optional<Mark> before = MarkOf(service, now);
    const bool isNews = !before || before->answer != mark.answer;
    m_services[service].mark = Mark{mark.answer, isNews ? mark.since : before->since, mark.until};
    m_hasChanged = true;
    return isNews;
}

void Choices::TakeMark(const std::string& service) {
    if (const auto choice = m_services.find(service); choice != m_services.end() && choice->second.mark) choice->second.mark.reset(), m_hasChanged = true;
}

Standing Choices::Of(const Service& service, Kind kind, bool hasKey, int64_t now) const {
    if (!service.Can(kind)) return Standing::NotBuilt;
    if (!IsOn(service.id)) return Standing::Off;
    if (!hasKey && service.isOwn) return Standing::NotSetUp;
    if (!hasKey && service.WantsKey(kind)) return Standing::NoKey;
    const std::optional<Mark> mark = MarkOf(service.id, now);
    return !mark || (mark->answer == Answer::Empty && service.IsOfPlan(kind)) ? Standing::Ready : mark->answer == Answer::BadKey ? Standing::KeyRefused : Standing::Empty;
}

long long Choices::NextJob() { return m_hasChanged = true, ++m_lastJob; }

std::string Words(const Service& service, Standing standing, int64_t until, int64_t now) {
    const std::string when = UntilWords(until, now);
    switch (standing) {
    case Standing::Ready: return std::format("{} is ready", service.name);
    case Standing::NotBuilt: return std::format("{} is not here yet", service.name);
    case Standing::Off: return std::format("{} is off", service.name);
    case Standing::NoKey: return std::format("{} has no key", service.name);
    case Standing::KeyRefused: return std::format("{} did not take its key", service.name);
    case Standing::NotSetUp: return std::format("{} is not set up", service.name);
    case Standing::Empty: break;
    }
    return std::format("{} has no credit{}{}", service.name, when.empty() ? "" : " ", when);
}

} // namespace next::services
