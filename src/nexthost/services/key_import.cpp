#include "nexthost/services/env_files.h"
#include "nexthost/services/services.h"
#include "platform/files.h"
#include <format>
#include <memory>
#include <set>
#include <stdexcept>

/// The import of keys from .env files, which only a click of the person starts. See docs/specs/ai-services.md.
namespace next::services {
namespace {

constexpr HostRoles kOnlyWindow = static_cast<HostRoles>(HostRole::Window);

/// Asks the window if this is the number of the button that the person just pressed there. A mod runs inside of a window, so what
/// Windows says of the program is not enough here.
std::function<Json()> AskForPress(HostBase& host, const HostCall& call) {
    struct Said {
        bool isThere = false;
        bool isPressed = false;
        std::string problem;
    };
    const auto said = std::make_shared<Said>();
    host.AskWindow(call.process, "service_press", {{"press", call.Get<std::string>("press", "")}}, [said](const Json& answer, const std::string& problem) {
        said->isThere = true, said->problem = problem;
        said->isPressed = problem.empty() && answer.is_object() && answer.value("isPressed", false);
    });
    return [said]() -> Json {
        if (!said->isThere) return {};
        if (!said->problem.empty()) throw std::runtime_error("The window could not say that its button was pressed: " + said->problem);
        if (!said->isPressed) throw std::runtime_error("Only the person brings keys, with the button of the page AI Services");
        return true;
    };
}

/// What `start` prepares on another thread, which begins only after the window said that the person pressed the button.
template <typename Start>
std::optional<Json> AfterPress(HostBase& host, HostCall& call, Start start) {
    if (!call.take) call.take = AskForPress(host, call);
    Json answer = call.take();
    if (answer.is_null()) return std::nullopt;
    if (call.notes.contains("isPressed")) return answer;
    call.notes["isPressed"] = true;
    call.take = start();
    return std::nullopt;
}

struct Wanted {
    Service service;
    std::string file, variable;
};

/// The keys as Windows encrypts them for this user, as when a window sends a typed one.
Json SealAll(const std::filesystem::path& folder, const std::vector<Wanted>& all) {
    Json sealed = Json::array();
    for (const Wanted& each : all) try {
            Wiped key;
            ReadEnvKey(folder, each.file, each.variable, each.service, key);
            const std::string closed = Seal(key);
            if (closed.empty()) throw std::runtime_error("Windows could not encrypt the key");
            sealed.push_back({{"service", each.service.id}, {"sealed", HexOf(closed)}});
        } catch (const std::exception& wrong) {
            sealed.push_back({{"service", each.service.id}, {"problem", wrong.what()}});
        }
    return sealed;
}

} // namespace

std::vector<HostOperation> Services::OfImport() {
    return {
        {"services.look", "The names of the variables with a key of a service in the .env files of a folder, after the person pressed the button. Never a key.", R"({"folder": {"type": "string"}, "press": {"type": "string"}})", {"folder", "press"}, RemoteEffect::Reads, kOnlyWindow,
         [this](HostBase& host, HostCall& call) -> std::optional<Json> {
             std::optional<Json> found = AfterPress(host, call, [&] {
                 return InBackground(host, [folder = PathFrom(call.Get<std::string>("folder", "")), services = m_services] {
                     const EnvLook look = LookForKeys(folder, services);
                     Json keys = Json::array();
                     for (const EnvKey& key : look.keys) keys.push_back({{"file", key.file}, {"variable", key.variable}, {"service", key.service}, {"same", key.same}, {"isOfServer", key.isOfServer}});
                     return Json{{"keys", std::move(keys)}, {"files", look.files}, {"others", look.others}, {"withoutKey", look.withoutKey}, {"isCut", look.isCut}};
                 });
             });
             if (found) for (Json& key : (*found)["keys"]) {
                 const std::string id = key["service"];
                 key["name"] = Find(m_services, id)->name, key["hasKey"] = m_keys.Has(id);
             }
             return found;
         }, true},
        {"services.import", "Keeps the keys that the person ticked, one for each service, after they pressed the button. The files stay as they are.", R"({"folder": {"type": "string"}, "press": {"type": "string"}, "keys": {"type": "array"}})", {"folder", "press", "keys"}, RemoteEffect::Changes, kOnlyWindow,
         [this](HostBase& host, HostCall& call) -> std::optional<Json> {
             const std::optional<Json> sealed = AfterPress(host, call, [&] {
                 std::vector<Wanted> all;
                 std::set<std::string> ids;
                 for (const Json& each : call.Get<Json>("keys", Json::array())) {
                     const Service* service = Find(m_services, each.value("service", ""));
                     if (!service || !ids.insert(service->id).second) throw std::runtime_error("Each key is for another service of the list");
                     all.push_back({*service, each.value("file", ""), each.value("variable", "")});
                 }
                 return InBackground(host, [folder = PathFrom(call.Get<std::string>("folder", "")), all = std::move(all)] { return SealAll(folder, all); });
             });
             if (!sealed) return std::nullopt;
             Json kept = Json::array(), problems = Json::array();
             for (const Json& each : *sealed) {
                 const Service& service = *Find(m_services, each["service"].get<std::string>());
                 try {
                     if (each.contains("problem")) throw std::runtime_error(each["problem"].get<std::string>());
                     m_keys.Set(service.id, each["sealed"].get<std::string>());
                     KeyChanged(host, service, "brought from a file");
                     kept.push_back(service.name);
                 } catch (const std::runtime_error& wrong) {
                     problems.push_back(std::format("{}: {}", service.name, wrong.what()));
                 }
             }
             Json answer = Changed(host);
             answer["kept"] = std::move(kept), answer["problems"] = std::move(problems);
             return answer;
         }, true},
    };
}

} // namespace next::services
