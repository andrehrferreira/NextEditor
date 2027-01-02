#include "team_page/shared_deletion.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "team_page/asset_words.h"
#include "ui/file_work.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <optional>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <cwctype>
#endif

namespace fs = std::filesystem;

namespace next {
namespace {

/// Seconds between two questions for what the host still has to delete, and never more than a tenth of the time.
constexpr double kBetween = 1, kTimesItsOwn = 10;
/// How many a notice names. The log has all.
constexpr size_t kNamed = 3;
/// How often a list may fail before it counts: the host drops one when many windows ask.
constexpr int kMostFailures = 5;

std::wstring Folded(const std::string& path) {
    std::wstring wide = PathFrom(path).generic_wstring();
#ifdef _WIN32
    CharUpperBuffW(wide.data(), static_cast<DWORD>(wide.size()));
#else
    for (wchar_t& ch : wide) ch = static_cast<wchar_t>(std::towupper(ch));
#endif
    return wide;
}

/// Removes the folders that are empty now, from the inside out.
void RemoveEmpty(const fs::path& folder) {
    std::error_code problem;
    std::vector<fs::path> inside;
    for (fs::directory_iterator each(folder, problem), end; !problem && each != end; each.increment(problem))
        if (std::error_code ignored; each->is_directory(ignored) && !each->is_symlink(ignored)) inside.push_back(each->path());
    for (const fs::path& each : inside) RemoveEmpty(each);
    fs::remove(folder, problem); // one that has something in it stays
}

} // namespace

SharedDeletion::SharedDeletion(const App& app, std::string path, bool isFolder)
    : m_path(std::move(path)), m_in(isFolder ? m_path + "/" : m_path), m_folder(app.folder), m_file(app.Resolve(m_path)), m_isFolder(isFolder) {
    if (!AssetsDesk::IsHere(app)) m_now = Now::Asks;
}

// ─── What the team shares of it ────────────────────────────────────────────

void SharedDeletion::AskPage(App& app, const std::string& id, const std::string& in, const std::shared_ptr<Reading>& reading, const Json& list) {
    Json fields{{"id", id}, {"from", reading->from}};
    if (list.is_null()) fields["in"] = in;
    else fields["list"] = list;
    app.link.Ask("team.assets", std::move(fields), [&app, id, in, asked = std::weak_ptr(reading)](const Json& answer, const std::string& problem) {
        const std::shared_ptr<Reading> now = asked.lock();
        if (!now) return;
        app.host.Wake();
        if (!problem.empty() || !answer.is_object()) return void(now->hasFailed = true);
        const Json assets = answer.value("assets", Json::array());
        now->from += assets.size();
        now->isDone = !std::ranges::all_of(assets, now->take) || assets.empty() || now->from >= answer.value("count", size_t{0});
        if (!now->isDone) AskPage(app, id, in, now, answer["list"]);
    });
}

void SharedDeletion::Read(App& app, std::function<bool(const Json&)> take) {
    m_reading = std::make_shared<Reading>();
    m_reading->take = std::move(take), m_reading->began = ImGui::GetTime();
    AskPage(app, m_project, m_in, m_reading, nullptr);
}

void SharedDeletion::Look(App& app) {
    if (!AssetsDesk::IsHere(app)) return void(m_now = Now::Asks);
    if (!app.assets.IsKnown()) return;
    const Json& project = app.assets.Project();
    if (!project.is_object() || !project.value("mayChange", false)) return void(m_now = Now::Asks);
    m_project = project["id"], m_now = Now::Looks;
    // Here these have a name that the list of the host does not have any more
    if (const AssetList* const list = app.assets.List(); list && m_isFolder)
        for (const auto& [from, line] : list->renamed)
            if (from.starts_with(m_in)) m_stays[from] = "somebody gave it another name";
    Read(app, [this](const Json& asset) { return TakeFound(asset); });
}

bool SharedDeletion::TakeFound(const Json& asset) {
    const std::string path = asset.value("path", ""), what = asset.value("what", ""), here = asset.value("here", ""), refused = asset.value("refused", "");
    const bool isMissing = what == "not-here", isOlder = what == "behind";
    if (what == "both") m_stays[path] = "it was changed here and by somebody else";
    if (!isMissing && !isOlder && what != "same") return true;
    if (asset.contains("get") && asset["get"].is_object()) return m_stays[path] = "something is done with it already", true;
    if (!refused.empty() && !here.empty()) return m_stays[path] = refused, true;
    Json versions = Json::array();
    for (const Json& version : asset.value("versions", Json::array())) versions.push_back(version.value("id", ""));
    m_files.push_back({{"path", path}, {"here", here}, {"versions", std::move(versions)}});
    m_missing += isMissing, m_older += isOlder;
    return true;
}

bool SharedDeletion::IsShared(const App& app) const {
    const Json& project = app.assets.Project();
    return m_now == Now::Asks && !m_files.empty() && AssetsDesk::IsHere(app) && project.is_object() && project.value("id", "") == m_project && project.value("mayChange", false);
}

std::string SharedDeletion::Text() const {
    if (!m_isFolder) return m_path + " is an asset that the team shares.";
    return std::format("{} has {} that the team shares.", m_path, CountText(static_cast<int64_t>(Count()), "asset", "assets"));
}

std::string SharedDeletion::Detail() const {
    std::string text;
    const auto add = [&](size_t count, const char* one, const char* more) {
        if (count) text += std::format("{} {} ", count, count == 1 ? one : more);
    };
    if (m_isFolder) {
        add(m_missing, "of them is not on this PC.", "of them are not on this PC.");
        add(m_older, "of them is newer in the team than here.", "of them are newer in the team than here.");
        add(m_stays.size(), "more cannot be deleted for the team now, and then it stays here too.", "more cannot be deleted for the team now, and then they stay here too.");
    } else if (m_older) {
        text = "The team has a newer one than the one here. ";
    }
    if (!text.empty()) text.back() = '\n';
    return text + (!m_isFolder ? "The one here" : m_stays.empty() ? "The whole folder here" : "The rest of the folder here") + " goes to the Recycle Bin both ways.";
}

// ─── The deletion ──────────────────────────────────────────────────────────

bool SharedDeletion::DeleteForAll(App& app) {
    if (!IsShared(app)) return false;
    m_answer = std::make_shared<Json>();
    if (!app.assets.DeleteForAll(app, m_files, [answer = std::weak_ptr(m_answer)](const Json& said) {
            if (const auto now = answer.lock()) *now = said;
        }))
        return false;
    m_isForAll = true, m_all = m_files.size() + m_stays.size(), m_now = Now::Pressed;
    return true;
}

void SharedDeletion::DeleteHere(App& app) {
    m_now = Now::Bins;
    m_working.Start([&host = app.host, file = m_file] {
        const std::string problem = host.MoveToBin(file);
        host.Wake();
        return problem;
    });
}

/// What is no asset goes, and a part without assets goes as one. The assets are for the host, or stay.
std::string SharedDeletion::BinRest(const Host& host, const fs::path& folder, const std::string& name, const Paths& assets) {
    std::error_code problem;
    std::vector<fs::path> inside;
    for (fs::directory_iterator each(folder, problem), end; !problem && each != end; each.increment(problem)) inside.push_back(each->path());
    std::string said = problem ? problem.message() : "";
    for (const fs::path& each : inside) {
        const std::string path = name + "/" + PathText(each.filename());
        const std::wstring folded = Folded(path);
        if (assets.contains(folded)) continue;
        const auto first = assets.lower_bound(folded + L"/");
        const std::string wrong = first != assets.end() && first->starts_with(folded + L"/") ? BinRest(host, each, path, assets) : host.MoveToBin(each);
        if (said.empty()) said = wrong;
    }
    return said;
}

void SharedDeletion::Take(App& app, const Json& answer) {
    for (const Json& each : answer.value("changed", Json::array())) m_stays[each.value("path", "")] = each.value("why", "");
    std::vector<std::string> open;
    for (const Document& document : app.documents)
        if (!m_stays.contains(document.path) && (document.path == m_path || document.path.starts_with(m_path + "/"))) open.push_back(document.path);
    for (const std::string& path : open) MoveDocuments(app, path, "");
    m_now = Now::Bins;
    for (const Json& each : m_files)
        if (const std::string path = each["path"]; !m_stays.contains(path)) m_sent.insert(path);
    if (!m_isFolder) return EndBin(app, "");
    Paths assets;
    for (const Json& each : m_files) assets.insert(Folded(each["path"]));
    for (const auto& [path, why] : m_stays) assets.insert(Folded(path));
    m_working.Start([&host = app.host, file = m_file, path = m_path, assets = std::move(assets)] {
        const std::string problem = BinRest(host, file, path, assets);
        host.Wake();
        return problem;
    });
}

void SharedDeletion::EndBin(App& app, const std::string& problem) {
    if (!problem.empty()) app.Notify(LogLevel::Error, "Explorer", m_isForAll ? "Not all of " + m_path + " was deleted here: " + problem : m_path + " was not deleted: " + problem);
    else if (!m_isForAll) MoveDocuments(app, m_path, "");
    if (!m_isForAll || m_isFolder) app.ScanNow();
    m_now = m_isForAll ? Now::Follows : Now::Over;
}

/// Waits until the host is done with all of it. What is in the list after that was not deleted.
void SharedDeletion::Follow(App& app) {
    const double now = ImGui::GetTime();
    if (m_sent.empty()) return Tidy(app);
    if (m_reading && m_reading->hasFailed) m_reading.reset(), ++m_failures, m_nextAt = now + kBetween;
    if (app.link.Now() != HostLink::State::On || m_failures > kMostFailures) {
        app.Notify(LogLevel::Warning, "Explorer", "The network went off before it said that all of " + m_path + " is deleted for the team. What is still in the tree may not be");
        return Tidy(app);
    }
    if (!m_reading) {
        if (now < m_nextAt) return app.host.WakeIn(m_nextAt - now);
        m_waits = false, m_left.clear(), m_open.clear();
        return Read(app, [this](const Json& asset) {
            const std::string path = asset.value("path", "");
            if (!m_sent.contains(path)) return true;
            const Json get = asset.value("get", Json());
            m_waits = get.is_object();
            if (!m_waits) m_left.push_back(path);
            else if (get.value("now", "") == "open") m_open = path;
            return !m_waits;
        });
    }
    if (!m_reading->isDone) return;
    m_nextAt = now + std::max(kBetween, kTimesItsOwn * (now - m_reading->began));
    m_reading.reset();
    if (!m_open.empty() && !std::exchange(m_saidOpen, true)) app.Notify(LogLevel::Info, "Explorer", m_open + " waits for a program that has it open, and is deleted after that");
    if (m_waits || (!m_left.empty() && !std::exchange(m_isSure, true))) {
        if (!m_waits) app.assets.AskAgain(); // for the reason
        return app.host.WakeIn(m_nextAt - now);
    }
    const Json get = app.assets.Project().is_object() ? app.assets.Project().value("get", Json()) : Json();
    const std::string problem = get.is_object() ? get.value("problem", "") : "";
    for (const std::string& path : m_left) m_stays[path] = problem.starts_with(path + ": ") ? problem.substr(path.size() + 2) : "it changed meanwhile, or a program has it open";
    Tidy(app);
}

void SharedDeletion::Tidy(App& app) {
    m_reading.reset(), m_now = Now::Tidies;
    m_working.Start([&host = app.host, file = m_file, isFolder = m_isFolder] {
        if (isFolder) RemoveEmpty(file);
        host.Wake();
        return std::string();
    });
}

void SharedDeletion::Tell(App& app) {
    m_now = Now::Over;
    app.ScanNow();
    if (m_stays.empty()) return;
    std::string few, all;
    size_t count = 0;
    for (const auto& [path, why] : m_stays) {
        if (count++ < kNamed) few += std::format("{}{}: {}", few.empty() ? "" : "; ", path, why);
        all += std::format("\n{}: {}", path, why);
    }
    if (!m_isFolder) return app.Notify(LogLevel::Warning, "Explorer", "Not deleted for the team. " + few);
    if (count > kNamed) app.Log(LogLevel::Warning, "Explorer", "Not deleted for the team:" + all), few += std::format("; and {} more, which are in the log", count - kNamed);
    app.Notify(LogLevel::Warning, "Explorer", std::format("{} of {} in {} not deleted for the team. {}", count, CountText(static_cast<int64_t>(m_all), "asset", "assets"), m_path, few));
}

void SharedDeletion::EndLook(App& app) {
    if (!AssetsDesk::IsHere(app)) m_reading.reset(), m_files.clear(), m_now = Now::Asks;
    if (!m_reading || (!m_reading->hasFailed && !m_reading->isDone)) return;
    const bool isAgain = m_reading->hasFailed && ++m_failures <= kMostFailures;
    if (m_reading->hasFailed) m_files.clear(), m_stays.clear(), m_missing = m_older = 0;
    m_reading.reset(), m_now = isAgain ? Now::Begins : Now::Asks;
    if (!isAgain) m_failures = 0;
    app.host.Wake();
}

void SharedDeletion::Update(App& app) {
    if (m_now == Now::Begins) return Look(app);
    if (m_now == Now::Looks) return EndLook(app);
    if (m_now == Now::Follows) return Follow(app);
    if (m_now == Now::Pressed) {
        if (m_answer->is_object()) return Take(app, *m_answer);
        if (app.team.IsWaiting()) return;
        // What the host says can have a name in it, and agents read the notices
        app.Notify(LogLevel::Error, "Explorer", m_path + " was not deleted: the team did not take it. The view Assets says why");
        return void(m_now = Now::Over);
    }
    if (std::optional<std::string> problem = m_working.Take()) m_now == Now::Bins ? EndBin(app, *problem) : Tell(app);
}

} // namespace next
