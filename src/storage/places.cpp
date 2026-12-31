#include "storage/places.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/process.h"
#include "storage/disk.h"
#include <algorithm>
#include <iterator>
#include <mutex>
#include <ranges>
#include <string_view>
#include <system_error>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Names of the variables that an editor gave, with ; between them, so that one that starts inside of it takes none for a choice of the person.
constexpr const wchar_t* kGiven = L"NEXTEDITOR_STORAGE";
/// Programs of Windows take the first two, and those of Git Bash the last one. All are given, or none.
constexpr const wchar_t* kTemporary[] = {L"TEMP", L"TMP", L"TMPDIR"};

struct Cache {
    const wchar_t* variable;
    const char* folder;
    bool isShared;
};
constexpr Cache kCaches[] = {
    {L"PYTHONPYCACHEPREFIX", "python", false},
    {L"ZIG_GLOBAL_CACHE_DIR", "zig", true},
    {L"PIP_CACHE_DIR", "pip", true},
    {L"npm_config_cache", "npm", true},
};

std::wstring ValueOf(const wchar_t* name) { return PathFrom(Variable(PathText(name))).wstring(); }

struct Search {
    GivenVariables found;
    std::string problem;
};

Search Find(const fs::path& project, const fs::path& temporary, const fs::path& builds) {
    AskNobodyForDisks();
    const std::wstring before = L";" + ValueOf(kGiven) + L";";
    const auto isGiven = [&](std::wstring_view name) { return before.contains(L";" + std::wstring(name) + L";"); };
    const auto isChoice = [&](const wchar_t* name) { return !ValueOf(name).empty() && !isGiven(name); };
    const fs::path own = PathFrom(NameOfFolder(project));
    Search search;
    if (!temporary.empty() && std::ranges::none_of(kTemporary, [&](const wchar_t* name) { return isChoice(name) && !IsTemporaryOfSystem(ValueOf(name)); })) {
        const fs::path folder = (temporary / own / "temp").make_preferred();
        search.problem = PrepareFolder(folder);
        if (search.problem.empty()) std::ranges::transform(kTemporary, std::back_inserter(search.found), [&](const wchar_t* name) { return std::pair(std::wstring(name), folder.wstring()); });
    }
    for (const Cache& cache : kCaches) {
        if (builds.empty() || isChoice(cache.variable)) continue;
        const fs::path folder = (builds / (cache.isShared ? fs::path(kSharedStorage) : own) / cache.folder).make_preferred();
        if (const std::string problem = PrepareFolder(folder); !problem.empty()) {
            search.problem += (search.problem.empty() ? "" : "; ") + problem;
            break; // the others are in the same place
        }
        search.found.emplace_back(cache.variable, folder.wstring());
    }
    if (search.found.empty()) return search;
    std::wstring names = ValueOf(kGiven);
    for (const auto& [name, value] : search.found)
        if (!isGiven(name)) names += (names.empty() ? L"" : L";") + name;
    search.found.emplace_back(kGiven, names);
    return search;
}

bool AreThere(const GivenVariables& found) {
    AskNobodyForDisks();
    std::error_code problem;
    return std::ranges::all_of(found, [&](const auto& each) { return each.first == kGiven || fs::is_directory(each.second, problem); });
}

} // namespace

bool IsSharedCache(std::string_view name) {
    return std::ranges::any_of(kCaches, [&](const Cache& cache) { return cache.isShared && name == cache.folder; });
}

/// The thread that asks the disks can outlive the window.
struct StoragePlaces::Said {
    std::mutex mutex;
    std::string problem;
};

void StoragePlaces::Keep(const fs::path& project, const std::string& temporary, const std::string& builds) {
    if (project.empty() || (temporary == m_temporary && builds == m_builds)) return;
    m_temporary = temporary, m_builds = builds;
    m_said = std::make_shared<Said>(); // what an earlier look says is about other settings
    GiveVariables([said = m_said, project, temporary, builds](const GivenVariables& before) {
        if (!before.empty() && AreThere(before)) return before; // only a look, because a write would wake the disk for each program
        Search search = Find(project, PathFrom(temporary), PathFrom(builds));
        const std::scoped_lock lock(said->mutex);
        said->problem = std::move(search.problem);
        return std::move(search.found);
    });
}

std::string StoragePlaces::TakeProblem() {
    if (!m_said) return "";
    const std::scoped_lock lock(m_said->mutex);
    return std::exchange(m_said->problem, "");
}

} // namespace next
