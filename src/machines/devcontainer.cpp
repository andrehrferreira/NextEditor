#include "machines/devcontainer.h"
#include "platform/files.h"
#include <algorithm>
#include <format>
#include <set>
#include <span>
#include <stdexcept>
#include <string_view>

namespace next {
namespace {

namespace fs = std::filesystem;
using namespace std::string_literals;

constexpr const char* kLife[] = {"initializeCommand", "onCreateCommand", "updateContentCommand", "postCreateCommand", "postStartCommand", "postAttachCommand"};
/// Read, or known and told in a text of its own.
constexpr std::string_view kKnown[] = {"$schema", "name", "image", "build", "dockerFile", "context", "workspaceFolder", "workspaceMount", "containerEnv", "remoteEnv", "containerUser", "remoteUser", "userEnvProbe",
                                       "init", "overrideCommand", "mounts", "runArgs", "privileged", "capAdd", "securityOpt", "waitFor", "shutdownAction", "features", "dockerComposeFile", "entrypoint", "id",
                                       "forwardPorts", "appPort", "portsAttributes", "otherPortsAttributes", "hostRequirements"};
/// Arguments of docker run that change nothing outside of the container. Those of the second list have a value.
constexpr std::string_view kHarmlessRun[] = {"--init", "--read-only", "-t", "--tty", "-i", "--interactive", "-it"};
constexpr std::string_view kHarmlessRunWithValue[] = {"--name", "-h", "--hostname", "-l", "--label", "-e", "--env", "-w", "--workdir", "-u", "--user", "-m", "--memory", "--memory-swap", "--memory-reservation", "--cpus", "-c", "--cpu-shares",
                                                      "--cpuset-cpus", "--shm-size", "--ulimit", "--pids-limit", "--stop-signal", "--stop-timeout", "--tmpfs", "--platform", "--cap-drop"};
constexpr std::string_view kHarmlessBuild[] = {"--no-cache", "--pull", "-q", "--quiet"};
constexpr std::string_view kHarmlessBuildWithValue[] = {"--progress", "--platform", "--label", "--target", "--build-arg"};

/// A text for a shell, a list of arguments, or an object with some of both.
bool IsCommand(const Json& json, bool mayHaveParts) {
    if (json.is_object()) return mayHaveParts && std::ranges::all_of(json, [](const Json& each) { return IsCommand(each, false); });
    return json.is_string() || (json.is_array() && !json.empty());
}

std::string TextOf(const Json& json) { return json.is_string() ? json.get<std::string>() : json.dump(); }

std::vector<std::string> Parts(const std::string& text, char between) {
    std::vector<std::string> parts;
    for (size_t from = 0;;) {
        const size_t end = text.find(between, from);
        parts.push_back(text.substr(from, end == std::string::npos ? end : end - from));
        if (end == std::string::npos) return parts;
        from = end + 1;
    }
}

/// Also through links: a folder of the project can lead out of it.
bool IsInside(const fs::path& place, const fs::path& folder) {
    std::error_code problem, other;
    const fs::path inner = fs::weakly_canonical(place, problem), outer = fs::weakly_canonical(folder, other);
    if (problem || other) return false;
#ifdef _WIN32
    const auto [end, _] = std::mismatch(outer.begin(), outer.end(), inner.begin(), inner.end(), [](const fs::path& one, const fs::path& another) { return _wcsicmp(one.c_str(), another.c_str()) == 0; });
#else
    const auto [end, _] = std::mismatch(outer.begin(), outer.end(), inner.begin(), inner.end());
#endif
    return end == outer.end();
}

/// Reads one of the two sources, the file or the entry of a label, into the plan.
class Reader {
public:
    Reader(ContainerPlan& plan, const DevcontainerPlaces& places, bool isOfImage, bool without) : m_plan(plan), m_places(places), m_isOfImage(isOfImage), m_without(without) {}

    void Read(const Json& all) {
        if (!all.is_object()) throw std::runtime_error("It is not an object");
        for (const auto& [name, _] : all.items())
            if (!std::ranges::contains(kKnown, name) && !std::ranges::contains(kLife, name) && !std::ranges::contains(m_plan.notUsed, name)) m_plan.notUsed.push_back(name);
        m_plan.ports.Add(all, m_plan.notUsed);
        if (!m_isOfImage) ReadFileOnly(all);
        ReadSimple(all);
        for (const auto& [name, value] : Object(all, "containerEnv").items()) {
            if (name.empty() || name.contains('=')) throw std::runtime_error("containerEnv has a variable without a right name");
            m_plan.containerEnv[name] = Text(value);
        }
        for (const auto& [name, value] : Object(all, "remoteEnv").items()) {
            if (name.empty() || name.contains('=')) throw std::runtime_error("remoteEnv has a variable without a right name");
            m_plan.remoteEnv[name] = value.is_null() ? std::nullopt : std::optional(Text(value));
        }
        for (const Json& mount : List(all, "mounts")) ReadMount(mount);
        if (all.value("privileged", false) && Allows("has all the rights of the computer of Docker", "privileged: true", "true")) m_plan.privileged = true;
        for (const Json& each : List(all, "capAdd"))
            if (const std::string value = Text(each); Allows("gets a right over Linux", "capAdd: " + TextOf(each), value)) AddNew(m_plan.capAdd, value);
        for (const Json& each : List(all, "securityOpt"))
            if (const std::string value = Text(each); Allows("changes what protects this PC", "securityOpt: " + TextOf(each), value)) AddNew(m_plan.securityOpt, value);
        if (all.contains("entrypoint")) m_plan.entrypoints.push_back(Text(all["entrypoint"]));
        for (const char* name : kLife) {
            if (!all.contains(name) || all[name].is_null() || all[name].empty()) continue;
            const Json command = Changed(all[name]);
            if (!IsCommand(command, true)) throw std::runtime_error(std::string(name) + " is no command");
            if (name == kLife[0] && (m_isOfImage || !Allows("runs here, not in the container", std::string(name) + ": " + all[name].dump(), command.dump()))) continue; // an image has none, by the reference
            m_plan.commands.push_back({name, command});
        }
    }

private:
    /// If it may happen. Every reach is told, also when it is left away.
    bool Allows(const std::string& what, const std::string& line, const std::string& value) {
        const ContainerReach reach{what, line, value, m_isOfImage};
        if (!std::ranges::any_of(m_plan.reaches, [&](const ContainerReach& each) { return each.what == what && each.line == line && each.value == value && each.isOfImage == m_isOfImage; })) m_plan.reaches.push_back(reach);
        return !m_without;
    }

    static Json Object(const Json& all, const char* name) {
        const Json found = all.value(name, Json::object());
        if (!found.is_object() && !found.is_null()) throw std::runtime_error(std::string(name) + " has to be an object");
        return found;
    }

    static Json List(const Json& all, const char* name) {
        const Json found = all.value(name, Json::array());
        if (!found.is_array() && !found.is_null()) throw std::runtime_error(std::string(name) + " has to be a list");
        return found;
    }

    static void AddNew(std::vector<std::string>& list, const std::string& value) {
        if (!std::ranges::contains(list, value)) list.push_back(value);
    }

    std::string Text(const Json& json) { return Changed(TextOf(json)); }

    Json Changed(const Json& json) {
        if (json.is_string()) return Changed(json.get<std::string>());
        Json changed = json;
        if (json.is_structured())
            for (Json& each : changed) each = Changed(Json(each));
        return changed;
    }

    /// The text with its ${...}. The value of one is not looked at again.
    std::string Changed(const std::string& text) {
        std::string changed;
        for (size_t from = 0;;) {
            const size_t start = text.find("${", from), end = start == std::string::npos ? start : text.find('}', start);
            if (end == std::string::npos) return changed + text.substr(from);
            changed += text.substr(from, start - from);
            changed += Variable(text.substr(start + 2, end - start - 2)).value_or(text.substr(start, end + 1 - start));
            from = end + 1;
        }
    }

    std::optional<std::string> Variable(const std::string& text) {
        const size_t colon = text.find(':');
        const std::string kind = text.substr(0, colon), rest = colon == std::string::npos ? "" : text.substr(colon + 1);
        const auto lastOf = [](const std::string& path) { return path.substr(path.find_last_of('/') + 1); };
        if (kind == "localEnv" || kind == "env") {
            const size_t end = rest.find(':');
            const std::string name = rest.substr(0, end), standard = end == std::string::npos ? "" : rest.substr(end + 1);
            const std::optional<std::string> value = m_places.variable(name);
            return Allows("takes a variable of this PC", name, value.value_or("")) ? value.value_or(standard) : standard;
        }
        if (kind == "localWorkspaceFolder") return PathText(m_places.project);
        if (kind == "localWorkspaceFolderBasename") return PathText(m_places.project.filename());
        if (kind == "devcontainerId") return m_places.id;
        if (kind == "containerWorkspaceFolder" && !m_plan.workspaceFolder.empty()) return m_plan.workspaceFolder;
        if (kind == "containerWorkspaceFolderBasename" && !m_plan.workspaceFolder.empty()) return lastOf(m_plan.workspaceFolder);
        return {};
    }

    void ReadFileOnly(const Json& all) {
        m_plan.name = all.contains("name") ? Text(all["name"]) : PathText(m_places.project.filename());
        if (all.contains("dockerComposeFile")) throw std::runtime_error("This project uses Docker Compose, which NextEditor cannot start yet.");
        for (const auto& [name, _] : Object(all, "features").items()) m_plan.features.push_back(name);
        const std::string usual = "/workspaces/" + PathText(m_places.project.filename());
        m_plan.workspaceMount = std::format("type=bind,source={},target={}", PathText(m_places.project), usual);
        if (all.contains("workspaceFolder")) m_plan.workspaceFolder = Text(all["workspaceFolder"]);
        if (all.contains("workspaceMount")) {
            const std::string mount = Text(all["workspaceMount"]);
            if (mount.empty() || AllowsMount(TextOf(all["workspaceMount"]), mount)) m_plan.workspaceMount = mount;
            for (const std::string& part : Parts(mount, ','))
                if (part.starts_with("target=") && m_plan.workspaceFolder.empty()) m_plan.workspaceFolder = part.substr(7);
        }
        if (m_plan.workspaceFolder.empty()) m_plan.workspaceFolder = usual;
        if (m_plan.workspaceFolder.front() != '/') throw std::runtime_error("workspaceFolder has to begin with /");
        ReadBuild(all);
        for (const auto& [text, value] : Options(List(all, "runArgs"), kHarmlessRun, kHarmlessRunWithValue, "runArgs", "changes how Docker starts it")) m_plan.runArgs.push_back(value);
    }

    void ReadBuild(const Json& all) {
        const Json build = Object(all, "build");
        const Json file = build.contains("dockerfile") ? build["dockerfile"] : all.value("dockerFile", Json());
        if (file.is_null()) {
            if (all.contains("image")) m_plan.image = Text(all["image"]);
            if (m_plan.image.empty()) throw std::runtime_error("The file names no image and no Dockerfile");
            // It stands alone among the arguments of docker, which would take this one for an option.
            if (m_plan.image.front() == '-' || std::ranges::any_of(m_plan.image, [](unsigned char letter) { return letter <= ' '; })) throw std::runtime_error("The image \"" + m_plan.image + "\" has no right name");
            return;
        }
        const fs::path folder = m_places.file.parent_path();
        const Json context = build.contains("context") ? build["context"] : all.value("context", Json("."));
        m_plan.dockerfile = (folder / PathFrom(Text(file))).lexically_normal();
        m_plan.context = (folder / PathFrom(Text(context))).lexically_normal();
        for (const auto& [path, raw] : {std::pair(m_plan.dockerfile, TextOf(file)), std::pair(m_plan.context, TextOf(context))})
            if (!IsInside(path, m_places.project) && !Allows("gives a folder of this PC to the image", raw, PathText(path))) throw std::runtime_error("Its image is made with files from outside of the project, so it does not start without them");
        if (build.contains("target")) m_plan.target = Text(build["target"]);
        for (const auto& [name, value] : Object(build, "args").items()) {
            if (name.empty() || name.contains('=')) throw std::runtime_error("build.args has one without a right name");
            m_plan.buildArguments.push_back(name + "=" + Text(value));
        }
        const Json cache = build.value("cacheFrom", Json::array());
        for (const Json& each : cache.is_array() ? cache : Json::array({cache})) {
            const std::string value = Text(each);
            if (value.find_first_of("=,") == std::string::npos || Allows("changes how Docker builds it", "cacheFrom: " + TextOf(each), value)) m_plan.cacheFrom.push_back(value);
        }
        for (const auto& [text, value] : Options(List(build, "options"), kHarmlessBuild, kHarmlessBuildWithValue, "build.options", "changes how Docker builds it")) m_plan.buildOptions.push_back(value);
    }

    /// Goes over arguments of docker. What is not for sure harmless is told, together with the value after it.
    std::vector<std::pair<std::string, std::string>> Options(const Json& list, std::span<const std::string_view> alone, std::span<const std::string_view> withValue, const std::string& name, const std::string& what) {
        std::vector<std::pair<std::string, std::string>> all, good;
        for (const Json& each : list) all.emplace_back(TextOf(each), Text(each));
        for (size_t i = 0; i < all.size();) {
            const std::string& argument = all[i].second;
            if (!argument.starts_with('-') || argument == "-" || argument == "--") throw std::runtime_error(std::format("{} has \"{}\", which belongs to no option", name, all[i].first)); // Docker would take it for the image
            const size_t equal = argument.find('=');
            const std::string option = argument.substr(0, equal);
            const bool takesNext = equal == std::string::npos && !std::ranges::contains(alone, option) && i + 1 < all.size() && (std::ranges::contains(withValue, option) || !all[i + 1].second.starts_with('-'));
            const std::string value = equal != std::string::npos ? argument.substr(equal + 1) : takesNext ? all[i + 1].second : "";
            const bool isVariable = option == "-e" || option == "--env" || option == "--build-arg";
            // Without a value Docker takes the one of this PC.
            const bool isHarmless = (equal == std::string::npos && std::ranges::contains(alone, option)) || (std::ranges::contains(withValue, option) && (equal != std::string::npos ? option.starts_with("--") : takesNext) && (!isVariable || value.contains('=')));
            const size_t count = takesNext ? 2 : 1;
            std::string line = name + ": " + all[i].first, real = argument;
            if (takesNext) line += " " + all[i + 1].first, real += "\n" + all[i + 1].second;
            const bool isDocker = real.contains("docker.sock") || real.contains("docker_engine");
            if (isHarmless || Allows(isDocker ? "controls Docker, and so this PC" : what, line, real)) good.insert(good.end(), all.begin() + static_cast<ptrdiff_t>(i), all.begin() + static_cast<ptrdiff_t>(i + count));
            i += count;
        }
        return good;
    }

    void ReadSimple(const Json& all) {
        const auto text = [&](const char* name, std::string& to) {
            if (all.contains(name) && !all[name].is_null()) to = Text(all[name]);
        };
        text("containerUser", m_plan.containerUser), text("remoteUser", m_plan.remoteUser), text("userEnvProbe", m_plan.userEnvProbe), text("waitFor", m_plan.waitFor);
        if (all.contains("shutdownAction")) m_plan.stopsWithWindow = all["shutdownAction"] != "none";
        if (all.contains("overrideCommand") && all["overrideCommand"].is_boolean()) m_plan.overrideCommand = all["overrideCommand"].get<bool>();
        m_plan.init |= all.value("init", false);
        for (const auto& [name, value] : Object(all, "hostRequirements").items()) {
            // How much of a card it wants is in an object, and Docker gives the whole one.
            const bool isNeeded = value == true || value.is_object();
            if (name == "gpu" && (isNeeded || value == "optional")) m_plan.card = std::max(m_plan.card, isNeeded ? CardUse::Needed : CardUse::Optional);
            if (name != "gpu" || (!isNeeded && value != "optional" && value != false)) AddNew(m_plan.notUsed, "hostRequirements." + name);
            else if (value.is_object())
                for (const auto& [part, _] : value.items()) AddNew(m_plan.notUsed, "hostRequirements.gpu." + part);
        }
    }

    void ReadMount(const Json& mount) {
        std::string raw;
        if (mount.is_object()) {
            for (const auto& [name, value] : mount.items()) raw += (raw.empty() ? "" : ",") + name + "=" + TextOf(value);
        } else raw = TextOf(mount);
        const std::string text = Changed(raw);
        if (!AllowsMount(raw, text)) return;
        // Of two for the same place the last one counts.
        const std::string target = Field(text, {"target", "dst", "destination"});
        std::erase_if(m_plan.mounts, [&](const std::string& each) { return Field(each, {"target", "dst", "destination"}) == target; });
        m_plan.mounts.push_back(text);
    }

    static std::string Field(const std::string& mount, std::initializer_list<std::string_view> names) {
        for (const std::string& part : Parts(mount, ','))
            if (const size_t equal = part.find('='); equal != std::string::npos && std::ranges::contains(names, part.substr(0, equal))) return part.substr(equal + 1);
        return "";
    }

    /// Looks at what Docker gets, and shows what the file has.
    bool AllowsMount(const std::string& raw, const std::string& text) {
        const std::string rawSource = Field(raw, {"source", "src"}), source = Field(text, {"source", "src"}), type = Field(text, {"type"});
        if (source.contains("docker.sock") || source.contains("docker_engine")) return Allows("controls Docker, and so this PC", rawSource, text);
        constexpr std::string_view kPlain[] = {"type", "source", "src", "target", "dst", "destination", "readonly", "ro", "consistency", "volume-nocopy", "tmpfs-size", "tmpfs-mode"};
        std::set<std::string> names;
        bool isPlain = !text.contains('"');
        for (const std::string& part : Parts(text, ',')) {
            std::string name = part.substr(0, part.find('='));
            isPlain &= std::ranges::contains(kPlain, name);
            if (name == "src") name = "source";
            if (name == "dst" || name == "destination") name = "target";
            isPlain &= names.insert(name).second;
        }
        if (isPlain && type == "tmpfs") return true;
        if (isPlain && type == "bind") {
            const fs::path place = PathFrom(source);
            const bool isOfLinux = source.empty() || source.starts_with('/') || source.starts_with('\\') || source.starts_with('~');
            if (!isOfLinux && IsInside(place.is_absolute() ? place : m_places.project / place, m_places.project)) return true;
            return Allows("sees a folder of this PC", rawSource.empty() ? raw : rawSource, text);
        }
        if (isPlain && (type == "volume" || type.empty()) && source.find_first_of("/\\") == std::string::npos) {
            if (source.empty() || rawSource.contains("${devcontainerId}")) return true; // of this container alone
            return Allows("uses a volume that other containers can have too", rawSource, text);
        }
        return Allows("sees something of this PC", raw, text);
    }

    ContainerPlan& m_plan;
    const DevcontainerPlaces& m_places;
    bool m_isOfImage;
    bool m_without;
};

/// The reference allows a comma after the last value, which the reader of JSON does not.
std::string WithoutLastCommas(std::string text) {
    size_t comma = std::string::npos;
    bool isInText = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char letter = text[i];
        if (isInText) {
            if (letter == '\\') ++i;
            else if (letter == '"') isInText = false;
            continue;
        }
        if (letter == '/' && i + 1 < text.size() && (text[i + 1] == '/' || text[i + 1] == '*')) {
            const bool isLine = text[i + 1] == '/';
            const size_t end = text.find(isLine ? "\n" : "*/", i + 2);
            if (end == std::string::npos) break;
            i = isLine ? end : end + 1;
        } else if (letter == ',') comma = i;
        else if ((letter == ']' || letter == '}') && comma != std::string::npos) text[comma] = ' ', comma = std::string::npos;
        else if (!std::string_view(" \t\r\n").contains(letter)) comma = std::string::npos, isInText = letter == '"';
    }
    return text;
}

} // namespace

std::vector<fs::path> FindDevcontainers(const fs::path& project) {
    std::vector<fs::path> files;
    std::error_code problem;
    if (project.empty()) return files;
    for (const char* place : {".devcontainer/devcontainer.json", ".devcontainer.json"})
        if (fs::is_regular_file(project / place, problem)) files.push_back((project / place).make_preferred());
    std::vector<fs::path> more;
    for (const fs::directory_entry& each : fs::directory_iterator(project / ".devcontainer", problem))
        if (const fs::path file = each.path() / "devcontainer.json"; fs::is_regular_file(file, problem)) more.push_back(fs::path(file).make_preferred());
    std::ranges::sort(more);
    files.insert(files.end(), more.begin(), more.end());
    return files;
}

ContainerPlan ReadDevcontainer(const std::string& text, const std::string& label, const DevcontainerPlaces& places, ContainerWithout without) {
    ContainerPlan plan;
    const char* from = "";
    try {
        const Json file = Json::parse(WithoutLastCommas(text.starts_with("\xEF\xBB\xBF") ? text.substr(3) : text), nullptr, true, true);
        // The label comes before the file, which has the last word. What the file says of the workspace is known first, for the variables.
        ContainerPlan ofFile;
        Reader(ofFile, places, false, without.ofFile).Read(file);
        plan.workspaceFolder = ofFile.workspaceFolder;
        if (!label.empty()) {
            from = "The label devcontainer.metadata of the image: ";
            const Json entries = Json::parse(label, nullptr, true, true);
            for (const Json& entry : entries.is_array() ? entries : Json::array({entries})) Reader(plan, places, true, without.ofImage).Read(entry);
            from = "";
        }
        plan.notUsed.clear(); // of the image, which is not the work of the person
        Reader(plan, places, false, without.ofFile).Read(file);
        std::ranges::stable_sort(plan.commands, {}, [](const ContainerCommand& each) { return std::ranges::find(kLife, each.name) - std::begin(kLife); });
        if (plan.waitFor != "initializeCommand" && !std::ranges::contains(kLife, plan.waitFor)) plan.waitFor = "updateContentCommand";
    } catch (const std::exception& problem) {
        plan.problem = std::string(from) + problem.what();
    }
    return plan;
}

std::string WithContainerVariables(const std::string& text, const std::map<std::string, std::string>& variables) {
    constexpr std::string_view kStart = "${containerEnv:";
    std::string changed;
    for (size_t from = 0;;) {
        const size_t start = text.find(kStart, from), end = start == std::string::npos ? start : text.find('}', start);
        if (end == std::string::npos) return changed + text.substr(from);
        const std::string inner = text.substr(start + kStart.size(), end - start - kStart.size());
        const size_t colon = inner.find(':');
        const auto found = variables.find(inner.substr(0, colon));
        changed += text.substr(from, start - from) + (found != variables.end() ? found->second : colon == std::string::npos ? "" : inner.substr(colon + 1));
        from = end + 1;
    }
}

} // namespace next
