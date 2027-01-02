#include "nexthost/team/projects.h"
#include "nexthost/team/members.h"
#include "nexthost/team/store.h"
#include "platform/files.h"
#include <algorithm>

namespace next::team {

namespace {

namespace fs = std::filesystem;

constexpr const char* kList = "projects.json";
constexpr const char* kNotOpen = "the list of the shared projects is not read yet";
constexpr const char* kNotShared = "this project is not shared";
constexpr size_t kMostProjects = 200, kMostPeople = 500, kMostAddress = 500, kMostParts = 50, kMostInPart = 240;
constexpr std::pair<Right, const char*> kRights[] = {{Right::kNone, "none"}, {Right::kGets, "gets"}, {Right::kChanges, "changes"}};

/// It is the name of a folder too, and comes from another PC.
bool IsProject(std::string_view id) {
    return (id.size() == 40 || id.size() == 64) && std::ranges::all_of(id, [](char letter) { return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'f'); });
}

const char* NameOf(Right right) {
    return std::ranges::find(kRights, right, &std::pair<Right, const char*>::first)->second;
}

std::optional<Right> RightFrom(const Json& json) {
    for (const auto& [right, name] : kRights)
        if (json.is_string() && json == name) return right;
    return {};
}

/// git gets it as an argument, and everybody of the team sees it.
bool IsAddress(const std::string& git) {
    if (git.size() > kMostAddress || git.starts_with('-') || std::ranges::any_of(git, [](char letter) { return letter <= ' ' || letter == 0x7F; })) return false;
    const auto hostOf = [&](size_t start) { return git.substr(start, git.find('/', start) - start); };
    if (git.starts_with("https://")) return !hostOf(8).empty() && !hostOf(8).contains('@'); // what is before the @ can be a key
    if (git.starts_with("ssh://")) return !hostOf(6).empty() && !hostOf(6).starts_with('-') && !hostOf(6).substr(0, hostOf(6).find('@')).contains(':');
    const size_t at = git.find('@'), colon = git.find(':'); // git@github.com:owner/game.git
    return at != std::string::npos && at > 0 && colon != std::string::npos && colon > at + 1 && git[at + 1] != '-' && colon + 1 < git.size() && git.find('/') > colon;
}

/// A file that is not there reads as empty. False when it is there and another program holds it.
bool ReadAll(const fs::path& file, std::string& text) {
    std::error_code problem;
    const fs::file_status status = fs::status(file, problem);
    text.clear();
    if (status.type() == fs::file_type::not_found) return true;
    text = ReadFile(file);
    const uintmax_t size = fs::file_size(file, problem);
    return !problem && text.size() == size;
}

} // namespace

Right Shared::Of(const std::string& person) const {
    if (person.empty()) return Right::kNone;
    const auto found = people.find(person);
    return found == people.end() ? all : std::max(all, found->second);
}

Json SharedJson(const Shared& shared) {
    Json people = Json::object();
    for (const auto& [person, right] : shared.people) people[person] = NameOf(right);
    Json json = {{"id", shared.id}, {"name", shared.name}, {"git", shared.git}, {"all", NameOf(shared.all)}, {"people", std::move(people)}};
    if (!shared.parts.empty()) json["parts"] = shared.parts;
    return json;
}

std::optional<Shared> ReadShared(const Json& json, std::string& problem) {
    const auto no = [&](const char* why) { return problem = why, std::nullopt; };
    if (!json.is_object()) return no("it is no project");
    for (const char* const key : {"id", "name", "git"})
        if (!json.contains(key) || !json[key].is_string()) return no("a field of the project is missing");
    Shared shared{.id = json["id"], .name = ShownName(json["name"].get_ref<const std::string&>()), .git = json["git"]};
    if (!IsProject(shared.id)) return no("the id of the project is not right");
    if (shared.name.empty()) return no("the project has no name");
    if (!shared.git.empty() && !IsAddress(shared.git)) return no("the address in git has to begin with https:// or be one of ssh, and has no key in it");
    const auto all = json.contains("all") ? RightFrom(json["all"]) : std::nullopt;
    if (!all || !json.contains("people") || !json["people"].is_object() || json["people"].size() > kMostPeople) return no("the rights of the project are not right");
    shared.all = *all;
    for (const auto& [person, value] : json["people"].items()) {
        const auto right = RightFrom(value);
        if (!right || person.empty() || person.size() > 64) return no("the rights of the project are not right");
        shared.people[person] = *right;
    }
    const Json parts = json.value("parts", Json::array());
    const auto isPart = [](const Json& part) {
        if (!part.is_string()) return false;
        const auto& text = part.get_ref<const std::string&>();
        return text.size() <= kMostInPart && text.find_first_not_of("!/ ") != std::string::npos && !text.starts_with('#') && !text.contains("..") && std::ranges::none_of(text, [](char letter) { return static_cast<unsigned char>(letter) < ' ' || letter == ':'; });
    };
    if (!parts.is_array() || parts.size() > kMostParts || !std::ranges::all_of(parts, isPart)) return no("the parts of the folder are not right");
    shared.parts = parts.get<std::vector<std::string>>();
    if (!parts.empty() && std::ranges::all_of(shared.parts, [](const std::string& part) { return part.starts_with('!'); })) return no("no part of the folder is shared");
    return shared;
}

std::unique_ptr<Projects::Project> Projects::Make(Shared shared) {
    const std::string id = shared.id;
    const auto mayChange = [this, id](const Record& record, const std::string& bytes) { return RightOf(id, m_means.personOf(record.by.pc)) == Right::kChanges && m_means.isSigned(record.by.pc, bytes, record.sign); };
    State state(id, m_pc, {m_means.sign, mayChange, m_means.random});
    auto project = std::make_unique<Project>(Project{.shared = {}, .folder = {}, .kinds = {}, .state = std::move(state)});
    SetShared(*project, std::move(shared));
    return project;
}

void Projects::SetShared(Project& project, Shared shared) {
    project.rules = shared.parts.empty() ? nullptr : std::make_shared<const AssetRules>(AssetRules::Of(shared.parts));
    project.shared = std::move(shared);
}

PathRules Projects::Project::Rules(std::function<bool(const std::string& path)> isAsset) const {
    if (rules) isAsset = [of = rules](const std::string& path) { return of->IsAsset(path); };
    return {folder, std::move(isAsset), kinds};
}

std::string Projects::Open(fs::path place, uint32_t pc) {
    Close();
    m_place = std::move(place), m_pc = pc;
    std::string problem;
    try {
        problem = Read();
    } catch (const Json::exception&) {
        problem = "the list of the shared projects is broken: " + PathText(m_place / kList);
    }
    m_isOpen = problem.empty();
    if (!m_isOpen) m_projects.clear();
    LookAtRights();
    return problem;
}

void Projects::Close() { m_projects.clear(), m_isOpen = false; }

std::string Projects::Read() {
    std::string text, problem;
    if (!ReadAll(m_place / kList, text)) return "another program holds the list of the shared projects";
    if (text.empty()) return "";
    const Json list = Json::parse(text);
    for (const Json& each : list.at("projects")) {
        auto shared = ReadShared(each.at("shared"), problem);
        if (!shared) return "the list of the shared projects is broken: " + problem;
        std::unique_ptr<Project> project = Make(std::move(*shared));
        project->folder = PathFrom(each.at("folder"));
        project->kinds = each.at("kinds").get<std::set<std::string>>();
        const std::string id = project->shared.id;
        if (!ReadAll(FileOf(id), text)) return "another program holds the state of a shared project";
        // Without a file it was never saved, or somebody deleted it: the state is a new one already
        if (!text.empty()) project->isWhole = project->state.Read(text);
        m_projects[id] = std::move(project);
    }
    return "";
}

std::string Projects::Write() const {
    Json projects = Json::array();
    for (const auto& [id, project] : m_projects) projects.push_back({{"shared", SharedJson(project->shared)}, {"folder", PathText(project->folder)}, {"kinds", project->kinds}});
    return WriteWhole(m_place / kList, Json{{"projects", std::move(projects)}}.dump(1) + "\n");
}

std::string Projects::Share(const Shared& shared) {
    if (!m_isOpen) return kNotOpen;
    std::string problem;
    auto good = ReadShared(SharedJson(shared), problem);
    if (!good) return problem;
    Project* const known = Find(good->id);
    if (!known && m_projects.size() >= kMostProjects) return "the team has too many projects";
    const std::string id = good->id;
    std::optional<Shared> before;
    if (known) before = known->shared, SetShared(*known, std::move(*good));
    else m_projects[id] = Make(std::move(*good));
    problem = Write();
    if (!problem.empty() && known) SetShared(*known, std::move(*before));
    else if (!problem.empty()) m_projects.erase(id);
    LookAtRights();
    return problem;
}

std::string Projects::Remove(const std::string& id) {
    if (!m_isOpen) return kNotOpen;
    const auto found = m_projects.find(id);
    if (found == m_projects.end()) return "";
    std::unique_ptr<Project> project = std::move(found->second);
    m_projects.erase(found);
    if (std::string problem = Write(); !problem.empty()) {
        m_projects[id] = std::move(project);
        return problem;
    }
    // A state that Windows does not delete now is read again when the project is shared again, which is as good as a new one
    std::error_code ignored;
    fs::remove(FileOf(id), ignored), fs::remove(FileOf(id).parent_path(), ignored);
    return "";
}

std::string Projects::SetFolder(const std::string& id, const fs::path& folder) {
    if (!m_isOpen) return kNotOpen;
    Project* const project = Find(id);
    if (!project) return kNotShared;
    std::error_code ignored;
    if (!folder.empty() && (!folder.is_absolute() || !fs::is_directory(folder, ignored))) return "the folder is not there";
    if (project->folder == folder || (!folder.empty() && fs::equivalent(project->folder, folder, ignored))) return "";
    for (const auto& [other, each] : m_projects)
        if (other != id && !folder.empty() && fs::equivalent(each->folder, folder, ignored)) return "the folder is the one of the project " + each->shared.name;
    // First the state: with the old folder it finds the files there again, while the old state would tell each older file of the new folder as new
    project->state.LeaveFolder();
    if (std::string problem = Save(id); !problem.empty()) return problem;
    const fs::path before = std::exchange(project->folder, folder);
    std::string problem = Write();
    if (!problem.empty()) project->folder = before;
    return problem;
}

std::string Projects::AllowKind(const std::string& id, const std::string& kind, bool isAllowed) {
    if (!m_isOpen) return kNotOpen;
    Project* const project = Find(id);
    if (!project) return kNotShared;
    if (kind.empty() || KindThatRuns("a" + kind) != kind) return "this kind does not run by itself";
    const std::set<std::string> before = project->kinds;
    if (isAllowed) project->kinds.insert(kind);
    else project->kinds.erase(kind);
    std::string problem = Write();
    if (!problem.empty()) project->kinds = before;
    return problem;
}

std::function<std::string()> Projects::Saver(const std::string& id) const {
    const Project* const project = Find(id);
    if (!project) return [] { return std::string(kNotShared); };
    return [&state = project->state, file = FileOf(id)] { return state.Save(file); };
}

void Projects::LookAtRights() {
    const std::string me = m_projects.empty() ? "" : m_means.personOf(m_pc);
    for (const auto& [id, project] : m_projects) project->state.SetMayChange(project->shared.Of(me) == Right::kChanges);
}

std::vector<Record> Projects::SignAgain(const std::string& id, const std::set<uint32_t>& removed) {
    Project* const project = Find(id);
    return project ? project->state.SignAgain(removed) : std::vector<Record>();
}

Projects::Project* Projects::Find(const std::string& id) {
    const auto found = m_projects.find(id);
    return found == m_projects.end() ? nullptr : found->second.get();
}

const Projects::Project* Projects::Find(const std::string& id) const {
    const auto found = m_projects.find(id);
    return found == m_projects.end() ? nullptr : found->second.get();
}

Right Projects::RightOf(const std::string& id, const std::string& person) const {
    const Project* const project = Find(id);
    return project ? project->shared.Of(person) : Right::kNone;
}

} // namespace next::team
