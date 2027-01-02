#include "team_page/assets_desk.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "settings/settings.h"
#include "team_page/asset_words.h"
#include "team_page/projects.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <imgui.h>

namespace next {
namespace {

/// Seconds between two questions for the projects, while somebody looks and while nobody does.
constexpr double kSeen = 1, kUnseen = 10;
/// The same for the list, which is dear: never more than a tenth of the time.
constexpr double kListSeen = 3, kListUnseen = 30, kTimesItsOwn = 10;
/// A list that another window ended begins again after this, and then after twice as long.
constexpr double kFirstWait = 1, kLongestWait = 30;

/// An asset as its line showed it, by which the host sees if it is still so.
Json AsShown(const AssetLine& line, const std::string& take) {
    Json versions = Json::array();
    for (const AssetVersion& version : line.versions) versions.push_back(version.id);
    Json shown{{"path", line.path}, {"here", line.here}, {"versions", std::move(versions)}};
    if (!take.empty()) shown["take"] = take;
    if (!line.from.empty()) shown["from"] = line.from;
    return shown;
}

std::string FirstWord(const std::string& text) { return text.substr(0, text.find_first_of("\r\n")); }

/// The address as others may see it: without the name and the password that somebody put in it. Empty when it is no address.
std::string PlainAddress(std::string address) {
    const size_t scheme = address.find("://"), from = scheme == std::string::npos ? 0 : scheme + 3;
    const size_t at = address.substr(0, address.find('/', from)).rfind('@');
    const bool isWeb = address.starts_with("https://"), isSsh = address.starts_with("ssh://") || (scheme == std::string::npos && at != std::string::npos);
    if (!isWeb && !isSsh) return "";
    if (at == std::string::npos) return address;
    if (isWeb) return address.erase(from, at + 1 - from);
    const size_t secret = address.find(':', from); // "ssh://git:word@host"
    return secret < at ? address.erase(secret, at - secret) : address;
}

/// The project without what changes at each moment of a download, to see if the list has to be read again.
std::string SignOf(Json project, const Json& board) {
    if (project["get"].is_object()) project["get"].erase("have");
    return project.dump(-1, ' ', false, Json::error_handler_t::replace) + std::to_string(board.value("version", 0LL));
}

} // namespace

ProjectOrigin OriginOf(const std::filesystem::path& folder) {
    ProjectOrigin origin;
    const auto git = [&](const std::vector<std::string>& words) {
        const ProgramResult said = RunProgram(FindGit(), words, folder);
        return said.started && said.code == 0 ? said.output : "";
    };
    if (git({"rev-parse", "--is-shallow-repository"}).starts_with("true")) return origin.isShallow = true, origin;
    std::string roots = git({"rev-list", "--max-parents=0", "HEAD"});
    while (!roots.empty() && (roots.back() == '\n' || roots.back() == '\r')) roots.pop_back();
    origin.id = roots.substr(roots.rfind('\n') + 1); // npos + 1 is 0
    origin.address = PlainAddress(FirstWord(git({"remote", "get-url", "origin"})));
    return origin;
}

void AssetsDesk::NoteDrawn() { m_drawnIn = ImGui::GetFrameCount(); }
bool AssetsDesk::IsSeen() const { return m_drawnIn >= ImGui::GetFrameCount() - 1; }

bool AssetsDesk::IsHere(const App& app) {
    return GetSettings().On("team.enabled") && app.HasFolder() && app.link.Now() == HostLink::State::On && app.team.Board().value("state", "") == "member";
}

void AssetsDesk::Forget() {
    m_known = std::make_shared<Known>();
    m_reading.reset(), m_arranging.Drop(), m_list.reset(), m_looking.Drop(), m_origin.reset();
    m_rows.clear(), m_readOf.clear(), m_listProblem.clear(), m_untouched.clear(), menu.reset(), ++m_rowsVersion;
    m_readAt = m_took = m_wait = 0;
}

size_t AssetsDesk::Waiting() const {
    size_t count = 0;
    if (m_list)
        for (size_t group = 0; group < kAssetGroups; ++group) count += group == static_cast<size_t>(AssetGroup::OnlyHere) ? 0 : m_list->groups[group].size();
    return count;
}

void AssetsDesk::Fold(const AssetRow& row) {
    m_isOpen[AssetFoldKey(row.group, row.path)] = !row.isOpen;
    if (m_list) m_rows = m_list->Rows(m_isOpen), ++m_rowsVersion;
}

void AssetsDesk::Press(App& app, const char* operation, std::vector<std::string> paths) {
    if (!Project().is_object() || paths.empty()) return;
    if (app.team.Press(app, operation, {{"id", Project()["id"]}, {"paths", std::move(paths)}}, AfterPress())) m_untouched.clear();
}

std::function<void(const Json&)> AssetsDesk::AfterPress() {
    return [this](const Json& answer) {
        m_readAt = 0, m_took = 0, m_known->at = kLongAgo, m_readOf.clear(); // a list that is on its way may be old too
        for (const Json& each : answer.is_object() ? answer.value("changed", Json::array()) : Json::array()) m_untouched[each.value("path", "")] = each.value("why", "");
    };
}

void AssetsDesk::Do(App& app, const char* operation, const AssetLine& line, const std::string& take) {
    if (Project().is_object() && app.team.Press(app, operation, {{"id", Project()["id"]}, {"files", Json::array({AsShown(line, take)})}}, AfterPress())) m_untouched.clear();
}

void AssetsDesk::AskDelete(App& app, const AssetLine& line) {
    if (!Project().is_object()) return;
    m_untouched.clear();
    app.team.Ask({"Delete " + NameOf(line.path) + " for the whole team?",
                  (line.here.empty() ? "It is not on this PC." : "The one here goes to the Recycle Bin.") + std::string(" On each other PC it stays until the person there deletes it too, and nobody can download it any more."),
                  icon::kTrash2, "Delete for all", "team.delete", {{"id", Project()["id"]}, {"files", Json::array({AsShown(line, "")})}}, AfterPress()});
}

bool AssetsDesk::DeleteForAll(App& app, Json files, std::function<void(const Json&)> then) {
    if (!Project().is_object()) return false;
    const auto both = [after = AfterPress(), then = std::move(then)](const Json& answer) { after(answer), then(answer); };
    if (!app.team.Press(app, "team.delete", {{"id", Project()["id"]}, {"files", std::move(files)}}, both)) return false;
    m_untouched.clear();
    return true;
}

void AssetsDesk::AskUnshare(App& app) {
    if (!Project().is_object()) return;
    m_untouched.clear();
    app.team.Ask(UnshareQuestion(app.ProjectName(), Project()["id"], AfterPress()));
}

Json AssetsDesk::Offered() const {
    if (m_origin && !m_origin->id.empty())
        for (const Json& each : m_known->offered)
            if (each.value("id", "") == m_origin->id) return each;
    return nullptr;
}

void AssetsDesk::AskUse(App& app) {
    if (const Json offered = Offered(); offered.is_object()) app.team.Ask(HaveQuestion(app, offered, app.folder, AfterPress()));
}

void AssetsDesk::AskProjects(App& app) {
    m_known->isAsking = true;
    app.link.Ask("team.projects", Json::object(), [known = std::weak_ptr(m_known), folder = PathText(app.folder), &host = app.host](const Json& answer, const std::string& problem) {
        const auto now = known.lock();
        if (!now) return;
        now->isAsking = false, now->at = ImGui::GetTime(), now->isKnown = true;
        now->problem = problem.empty() ? answer.value("problem", "") : problem;
        now->project = nullptr, now->offered = answer.is_object() ? answer.value("offered", Json::array()) : Json::array();
        for (const Json& each : answer.is_object() ? answer.value("projects", Json::array()) : Json::array())
            if (const std::string at = each.value("folder", ""); at.size() == folder.size() && Matches(at, folder)) now->project = each;
        host.Wake();
    });
}

void AssetsDesk::AskPage(App& app, const Json& list) {
    Json fields{{"id", m_known->project["id"]}, {"from", m_reading->from}};
    if (!list.is_null()) fields["list"] = list;
    app.link.Ask("team.assets", std::move(fields), [this, reading = std::weak_ptr(m_reading), isFirst = list.is_null(), &app](const Json& answer, const std::string& problem) {
        const auto now = reading.lock();
        if (!now) return;
        app.host.Wake();
        // The next page is refused when the host dropped the list, such as at a new start of it. What else is wrong is said at the first one.
        if (!isFirst && !problem.empty()) return void(now->isOld = true);
        if (!problem.empty() || !answer.is_object()) return void(now->problem = problem.empty() ? "The host gave no list of the assets" : problem);
        const Json assets = answer.value("assets", Json::array());
        for (const Json& each : assets)
            if (AssetLine line; ReadAssetLine(each, line)) now->lines.push_back(std::move(line));
        now->all = answer.value("count", size_t{0}), now->from += assets.size();
        if (assets.empty() || now->from >= now->all) now->isDone = true;
        else if (now == m_reading) AskPage(app, answer["list"]);
    });
}

void AssetsDesk::Follow(App& app) {
    const double now = ImGui::GetTime();
    if (std::optional<std::shared_ptr<AssetList>> fresh = m_arranging.Take()) {
        // One of 100 thousand takes a moment to go away, so that is not done here
        if (m_list) std::thread([old = std::move(m_list)]() mutable { old.reset(); }).detach();
        m_list = std::move(*fresh), m_rows = m_list->Rows(m_isOpen), ++m_rowsVersion;
        app.host.Wake();
    }
    if (m_reading && m_reading->isOld) {
        m_wait = m_wait == 0 ? kFirstWait : std::min(2 * m_wait, kLongestWait);
        m_readAt = now + m_wait, m_reading.reset();
    } else if (m_reading && !m_reading->problem.empty()) {
        m_listProblem = m_reading->problem, m_readAt = now + kListSeen, m_reading.reset();
    } else if (m_reading && m_reading->isDone) {
        m_took = now - m_reading->began, m_wait = 0, m_listProblem.clear();
        m_readAt = now + std::max(IsSeen() ? kListSeen : kListUnseen, kTimesItsOwn * m_took);
        auto made = std::make_shared<AssetList>();
        made->lines = std::move(m_reading->lines), made->all = m_reading->all;
        m_reading.reset();
        m_arranging.Start([made, &host = app.host] {
            made->Arrange();
            host.Wake();
            return made;
        });
    }
    if (m_reading || m_arranging.IsWorking() || !Project().is_object()) return;
    const std::string sign = SignOf(Project(), app.team.Board());
    // Somebody who begins to look does not wait for the time of nobody
    const double most = now + std::max({kListSeen, kTimesItsOwn * m_took, m_wait});
    if (IsSeen()) m_readAt = std::min(m_readAt, most);
    if (sign != m_readOf && m_wait == 0) m_readAt = std::min(m_readAt, now + (m_list ? 2 * m_took : 0));
    if (now < m_readAt) return app.host.WakeIn(m_readAt - now);
    m_readOf = sign;
    m_reading = std::make_shared<Reading>();
    m_reading->began = now;
    AskPage(app, nullptr);
}

void AssetsDesk::Update(App& app) {
    for (const auto& each : deletions) each->Update(app);
    std::erase_if(deletions, [](const auto& each) { return each->IsOver(); });
    if (!IsHere(app)) {
        if (m_known->isKnown || m_known->isAsking || m_list || m_reading) Forget();
        return;
    }
    const double now = ImGui::GetTime();
    if (!m_known->isAsking) {
        if (const double due = m_known->at + (IsSeen() ? kSeen : kUnseen); now >= due) AskProjects(app);
        else app.host.WakeIn(due - now);
    }
    if (m_known->isKnown && !Project().is_object()) {
        if (m_list || m_reading) m_list.reset(), m_reading.reset(), m_arranging.Drop(), m_rows.clear(), m_readOf.clear(), m_readAt = 0, ++m_rowsVersion;
        if (auto origin = m_looking.Take()) m_origin = std::move(*origin);
        else if (IsSeen() && !m_origin && !m_looking.IsWorking())
            m_looking.Start([folder = app.folder, &host = app.host] {
                auto said = std::make_shared<ProjectOrigin>(OriginOf(folder));
                host.Wake();
                return said;
            });
    }
    Follow(app);
}

Json AssetsDesk::State(const App& app) const {
    Json groups = Json::array();
    if (m_list)
        for (const auto& group : m_list->groups) groups.push_back(group.size());
    return {{"isWaiting", app.team.IsWaiting()}, {"isKnown", IsKnown()}, {"isShared", Project().is_object()}, {"hasOrigin", m_origin != nullptr}, {"isRead", m_list != nullptr}, {"waiting", Waiting()}, {"groups", groups}, {"lines", shown}, {"cut", cut}, {"hint", hint}, {"marks", marks}, {"deletions", deletions.size()}, {"question", app.team.State()["question"]}};
}

} // namespace next
