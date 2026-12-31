#include "storage/folders.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/process.h"
#include "storage/disk.h"
#include "storage/places.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <iterator>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Names of folders that programs make again. git has the last word: none is touched that it does not ignore.
constexpr const char* kKnown[] = {
    ".zig-cache", "zig-cache", "zig-out", "build", "out", "dist", "target", "obj", "tmp", "temp", ".tmp", ".temp", "node_modules", "__pycache__", ".cache",
    "DerivedDataCache", "Intermediate", ".pytest_cache", ".mypy_cache", ".ruff_cache", ".tox", ".next", ".nuxt", ".turbo", ".parcel-cache", ".svelte-kit",
    ".gradle", "cmake-build-debug", "cmake-build-release",
};
constexpr const char* kTemporary[] = {"tmp", "temp", ".tmp", ".temp"};
/// How many folders below the project they are looked for.
constexpr int kDeepest = 3;
constexpr const char* kMoved = "moved";
/// The folder beside a folder that is moved, in which the old one waits.
constexpr std::string_view kAside = ".next-move-";
/// What a disk needs besides the files themselves.
constexpr uint64_t kSpare = 64 << 20, kPerFile = 4096;
constexpr const char* kCanceled = "it was canceled";

bool IsOneOf(const fs::path& name, const auto& names) {
    return std::ranges::any_of(names, [&](const char* each) { return IsSameName(name, each); });
}

/// `path` is this folder or below it, only from the letters of both.
bool IsBelow(const fs::path& path, const fs::path& folder) {
    if (path.empty() || folder.empty()) return false;
    for (fs::path at = path;; at = at.parent_path()) {
        if (IsSamePath(at, folder)) return true;
        if (at == at.parent_path()) return false;
    }
}

/// "tools/out" as one name, "tools+out", so that no two folders of a project have the same.
std::string KeyOf(std::string_view name) {
    std::string key;
    for (const char letter : name) key += letter == '/' ? "+" : letter == '+' ? "%2B" : letter == '%' ? "%25" : std::string(1, letter);
    return key;
}
std::string NameOf(std::string_view key) {
    std::string name;
    for (const char letter : key) name += letter == '+' ? '/' : letter;
    return Decoded(name);
}

fs::path AsideOf(const fs::path& place) { return place.parent_path() / (fs::path(kAside) += place.filename()); }
fs::path OwnOf(const StorageScope& scope, const fs::path& base) { return base / PathFrom(NameOfFolder(scope.project)); }
fs::path TargetFor(const StorageScope& scope, const StorageRow& row) {
    const fs::path& base = IsOneOf(row.place.filename(), kTemporary) ? scope.temporary : scope.builds;
    return base.empty() ? base : OwnOf(scope, base) / kMoved / PathFrom(KeyOf(row.name)) / row.place.filename();
}
/// Where Move of this project puts the folder with this name, under any setting that there was.
bool IsOurs(const StorageScope& scope, const std::string& name, const fs::path& target) {
    const fs::path key = target.parent_path(), moved = key.parent_path();
    return IsSameName(target.filename(), PathFrom(name).filename()) && IsSameName(key.filename(), PathFrom(KeyOf(name))) && moved.filename() == kMoved &&
           IsSameName(moved.parent_path().filename(), PathFrom(NameOfFolder(scope.project)));
}

/// The folders of the settings, each one once.
std::vector<fs::path> BasesOf(const StorageScope& scope) {
    std::vector<fs::path> bases;
    for (const fs::path& base : {scope.temporary, scope.builds})
        if (base.is_absolute() && (bases.empty() || !IsSamePath(bases[0], base))) bases.push_back(base);
    return bases;
}

struct Finding {
    const StorageScope& scope;
    const std::atomic<bool>& isStopped;
    std::vector<StorageRow> rows;

    bool Has(const fs::path& place) const {
        return std::ranges::any_of(rows, [&](const StorageRow& row) { return IsSamePath(row.place, place); });
    }
    void Add(StorageKind kind, std::string name, fs::path place, fs::path files) { rows.push_back({kind, std::move(name), place.make_preferred(), files.make_preferred(), {}, {}, {}, {}, {}}); }

    void AddFolder(const std::string& name, const fs::path& place) {
        const fs::path target = TargetOf(place);
        const bool isMoved = !target.empty() && IsOurs(scope, name, target);
        Add(isMoved ? StorageKind::Moved : StorageKind::Folder, name, place, isMoved ? target : place);
    }
    void AddAside(const std::string& name, const fs::path& place) {
        const fs::path files = AsideOf(place) / place.filename(), target = TargetOf(place);
        if (IsThere(files)) Add(!target.empty() && IsOurs(scope, name, target) && IsThere(target) ? StorageKind::Old : StorageKind::Interrupted, name, place, files);
    }

    void Search(const fs::path& folder, const std::string& above, int depth) {
        for (const FolderIn& each : FoldersIn(folder)) {
            if (isStopped) return;
            const std::string leaf = PathText(each.name), name = above + leaf;
            if (leaf == ".git") continue;
            if (leaf.starts_with(kAside)) {
                const std::string old = leaf.substr(kAside.size());
                if (!each.isLink) AddAside(above + old, folder / PathFrom(old));
            } else if (IsOneOf(each.name, kKnown)) {
                AddFolder(name, folder / each.name);
            } else if (!each.isLink && depth < kDeepest) {
                Search(folder / each.name, name + "/", depth + 1);
            }
        }
    }

    /// One that the person named. Nothing outside of the project counts, and nothing of git.
    void AddNamed(const std::string& text) {
        const fs::path typed = PathFrom(text).lexically_normal();
        const fs::path name = typed.has_filename() ? typed : typed.parent_path();
        if (name.empty() || name == "." || name.has_root_path() || std::ranges::any_of(name, [](const fs::path& part) { return part == ".." || IsSameName(part, ".git"); })) return;
        fs::path folder = scope.project;
        std::string above;
        for (auto part = name.begin(); part != name.end(); ++part) { // each name as the disk has it
            const std::vector<FolderIn> inside = FoldersIn(folder);
            const auto found = std::ranges::find_if(inside, [&](const FolderIn& each) { return IsSameName(each.name, *part); });
            if (found == inside.end()) return;
            above += (above.empty() ? "" : "/") + PathText(found->name);
            folder /= found->name;
            if (Has(folder)) return; // it is already there, or inside of one that is
        }
        std::erase_if(rows, [&](const StorageRow& row) { return IsBelow(row.place, folder); });
        AddFolder(above, folder);
    }

    void AddBase(const fs::path& base) {
        const fs::path own = OwnOf(scope, base);
        for (const FolderIn& each : FoldersIn(own))
            if (!each.isLink && each.name != kMoved) Add(StorageKind::Cache, PathText(each.name), own / each.name, own / each.name);
        for (const FolderIn& key : FoldersIn(own / kMoved)) {
            if (key.isLink) continue;
            for (const FolderIn& leaf : FoldersIn(own / kMoved / key.name)) {
                const std::string name = NameOf(PathText(key.name));
                const fs::path place = scope.project / PathFrom(name), files = own / kMoved / key.name / leaf.name;
                if (leaf.isLink || !IsOurs(scope, name, files)) continue;
                if (!IsSamePath(TargetOf(place), files)) Add(StorageKind::Rest, name, files, files);
                else if (!Has(place)) AddFolder(name, place);
            }
        }
        if (IsThere(base / kSharedStorage)) Add(StorageKind::Shared, kSharedStorage, base / kSharedStorage, base / kSharedStorage);
    }
};

ProgramResult AskGit(const fs::path& folder, const std::vector<std::string>& arguments) {
    const fs::path git = FindGit();
    if (git.empty()) return {};
    // Those of a git that started the editor would ask about its own repository.
    return RunProgram(git, arguments, folder, {}, VariablesWith({L"GIT_DIR", L"GIT_WORK_TREE", L"GIT_INDEX_FILE", L"GIT_PREFIX", L"GIT_LITERAL_PATHSPECS", L"GIT_GLOB_PATHSPECS", L"GIT_NOGLOB_PATHSPECS", L"GIT_ICASE_PATHSPECS"}, {}), 1 << 16);
}

/// Why something in it may be nowhere else, empty when git says that all of it can be made again. Any answer that is not clear counts as a reason.
std::string WhyGitKeeps(const fs::path& project, const fs::path& place) {
    // A project without git can be inside of a folder that the repository around it ignores, with all of its work.
    const ProgramResult own = AskGit(project, {"check-ignore", "-q", "--", "."});
    if (!own.started) return "Git did not start, and only git knows what can be made again";
    if (own.code != 1) return "The project is not in git, and only git knows what can be made again";
    const std::string leaf = PathText(place.filename());
    const ProgramResult kept = AskGit(place.parent_path(), {"ls-files", "-z", "--", ":(icase,literal)" + leaf});
    if (!kept.started || kept.code != 0 || kept.isTooLong || !kept.output.empty()) return "Files of it are in git";
    const ProgramResult ignored = AskGit(place.parent_path(), {"check-ignore", "-q", "--", leaf});
    if (!ignored.started || ignored.code != 0) return "Git does not ignore it, so it may hold work";
    return "";
}

/// The way from `above` to it has no link. One before that is the choice of the person.
bool IsAt(const fs::path& path, const fs::path& above) {
    const fs::path real = RealPath(above), from = fs::path(above).lexically_normal().make_preferred();
    return !real.empty() && IsSamePath(RealPath(path), real / fs::path(path).lexically_normal().make_preferred().lexically_relative(from.has_filename() ? from : from.parent_path()));
}

/// The folder of the setting, from <setting>/<project>/moved/<key>/<name>.
fs::path BaseOf(const fs::path& target) { return target.parent_path().parent_path().parent_path().parent_path(); }

/// Why it is not where it seems to be, empty when no part of the way to it is a link of somebody else.
std::string WhyElsewhere(const StorageScope& scope, const StorageRow& row) {
    const char* const linked = "It is a link that something else made, or behind one";
    if (row.kind == StorageKind::Folder) return IsAt(row.files, scope.project) ? "" : linked;
    if (row.kind == StorageKind::Interrupted || row.kind == StorageKind::Old) {
        if (!IsAt(row.files, scope.project)) return linked;
        const fs::path target = TargetOf(row.place);
        const bool isMoved = !target.empty() && IsOurs(scope, row.name, target) && IsSamePath(RealPath(row.place), RealPath(target)) && !RealPath(target).empty();
        return isMoved == (row.kind == StorageKind::Old) ? "" : "It changed meanwhile";
    }
    if (row.kind == StorageKind::Moved) {
        const bool isWhole = IsAt(row.place.parent_path(), scope.project) && IsSamePath(TargetOf(row.place), row.files) && IsOurs(scope, row.name, row.files) && IsThere(row.files);
        if (!isWhole) return "What it leads to is not there";
        return IsAt(row.files, BaseOf(row.files)) ? "" : linked;
    }
    if (row.kind == StorageKind::Rest && IsSamePath(TargetOf(scope.project / PathFrom(row.name)), row.files)) return "It changed meanwhile";
    const auto bases = BasesOf(scope);
    const auto base = std::ranges::find_if(bases, [&](const fs::path& each) { return IsBelow(row.files, each); });
    return base != bases.end() && IsAt(row.files, *base) ? "" : linked;
}

std::string WhyNotTouched(const StorageScope& scope, const StorageRow& row) {
    if (!row.size.problem.empty()) return "Not all of it can be read: " + row.size.problem;
    if (std::string reason = WhyElsewhere(scope, row); !reason.empty()) return reason;
    if (row.size.hasRepository) return "A repository of git is inside, and its work could be nowhere else";
    const fs::path real = RealPath(row.files);
    if (std::ranges::any_of(BasesOf(scope), [&](const fs::path& base) { return IsBelow(RealPath(base), real); })) return "A folder of the settings is inside of it";
    if (row.kind == StorageKind::Shared) {
        const std::vector<FolderIn> inside = FoldersIn(row.files);
        const bool isOther = std::ranges::any_of(inside, [](const FolderIn& each) { return each.isLink || !IsSharedCache(PathText(each.name)); });
        std::error_code unknown;
        const auto all = std::distance(fs::directory_iterator(row.files, unknown), fs::directory_iterator());
        return isOther || std::cmp_not_equal(all, inside.size()) ? "Something that is not from the editor is inside" : "";
    }
    // Those are only what the editor made or what git ignored when it was moved.
    return row.kind == StorageKind::Cache || row.kind == StorageKind::Rest ? "" : WhyGitKeeps(scope.project, row.place);
}

std::string WhyNotMoved(const StorageScope& scope, const StorageRow& row) {
    if (row.kind != StorageKind::Folder) return "Only a folder of the project can be moved";
    const char* const setting = IsOneOf(row.place.filename(), kTemporary) ? "storage.temp-folder" : "storage.build-folder";
    const fs::path target = TargetFor(scope, row);
    if (target.empty()) return std::format("The setting {} does not say where to", setting);
    if (!target.is_absolute() || PathText(target).starts_with("//")) return std::format("The setting {} has to name a folder on a disk of this computer", setting);
    if (std::string reason = WhyNoDisk(target); !reason.empty()) return reason;
    if (IsBelow(target, scope.project)) return std::format("The folder of the setting {} is in the project itself", setting);
    if (row.size.links) return std::format("{} inside, which a copy would lose", row.size.links == 1 ? "A link is" : std::format("{} links are", row.size.links));
    if (IsThere(AsideOf(row.place) / row.place.filename())) return "A move of it was interrupted. Put that one back first";
    if (IsThere(target)) return "An earlier move left files in " + PathText(target) + ". Clean those first";
    const uint64_t needed = row.size.bytes + (row.size.files + row.size.folders) * kPerFile + kSpare;
    const std::optional<uint64_t> free = FreeOnDisk(target);
    if (!free) return std::format("The disk {} does not answer", DiskName(target));
    if (*free < needed) return std::format("It needs {}, and the disk {} has only {}", StorageText(needed), DiskName(target), StorageText(*free));
    return "";
}

constexpr const char* kTurnTaken = "Another window of the editor works on these folders now";
constexpr const char* kInUse = "A program uses it. Close what has files of it open, and try again";

/// Another program, such as one that looks for viruses, can have it open for a moment.
std::string MovePatiently(const fs::path& from, const fs::path& to) {
    std::string problem = MoveOnDisk(from, to);
    for (int i = 0; i < 20 && !problem.empty() && !IsThere(to); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        problem = MoveOnDisk(from, to);
    }
    return problem;
}

/// Takes the empty folder away in which an old one waited. What cannot be deleted stays, and git ignores it.
void ClearAside(const fs::path& place) {
    const fs::path aside = AsideOf(place);
    if (IsThere(aside / place.filename())) return;
    if (IsLink(aside / "link")) DeleteOne(aside / "link");
    DeleteOne(aside / ".gitignore");
    DeleteOne(aside);
}

bool IsSame(const TreeSize& one, const TreeSize& other, bool withDates) {
    return one.problem.empty() && other.problem.empty() && one.files == other.files && one.folders == other.folders && one.links == other.links && one.bytes == other.bytes &&
           one.names == other.names && (!withDates || one.dates == other.dates);
}

/// A move until the old folder can go. Until then all of it can be put back.
class Moving {
public:
    Moving(const StorageScope& scope, const StorageRow& row, StorageWork& work)
        : m_scope(scope), m_row(row), m_work(work), m_target(TargetFor(scope, row).make_preferred()), m_aside(AsideOf(row.place)), m_old(m_aside / row.place.filename()) {}

    const fs::path& Old() const { return m_old; }

    std::string Take() {
        std::string problem = Copy();
        if (problem.empty()) problem = Swap();
        return problem;
    }

    /// Returns what could not be put back, empty when all is as before.
    std::string PutBack() {
        const std::atomic<bool> isStopped = false; // the person stopped the move, and not this
        if (IsSamePath(TargetOf(m_row.place), m_target))
            if (const std::string problem = DeleteOne(m_row.place); !problem.empty()) return "The new link could not be taken away, and the old files are in " + PathText(m_old) + ": " + problem;
        if (IsThere(m_old))
            if (const std::string problem = MovePatiently(m_old, m_row.place); !problem.empty()) return "The old files are in " + PathText(m_old) + ", because their place is not free: " + problem;
        ClearAside(m_row.place);
        if (!m_isCopied) return "";
        if (!IsThere(m_target)) return DeleteOne(m_target.parent_path()), ""; // a copy that failed took itself away
        // A program can have written there while the link was in its place.
        if (m_isLinked && !IsSame(LookInside(m_target, isStopped), m_copy, true)) return "What programs wrote meanwhile is in " + PathText(m_target);
        std::atomic<uint64_t> bytes = 0;
        std::string problem = DeleteInside(RealPath(m_target), isStopped, bytes);
        if (problem.empty()) problem = DeleteOne(m_target);
        DeleteOne(m_target.parent_path()); // only when it is empty
        return problem.empty() ? "" : "The copy could not be deleted: " + problem;
    }

private:
    std::string Go(StorageStep step) {
        m_work.step = step;
        if (m_work.onStep) m_work.onStep(step);
        return m_work.copy.isStopped ? kCanceled : "";
    }

    std::string Copy() {
        if (std::string problem = Go(StorageStep::Copy); !problem.empty()) return problem;
        std::error_code problem;
        fs::create_directories(m_target.parent_path(), problem);
        if (problem) return PathText(m_target.parent_path()) + ": " + problem.message();
        if (!IsAt(m_target.parent_path(), BaseOf(m_target))) return PathText(m_target.parent_path()) + " is behind a link";
        m_isCopied = true; // nothing was there, so what is there from now on is the copy
        if (std::string failed = CopyOnDisk(m_row.place, m_target, m_work.copy); !failed.empty()) return failed;

        if (std::string failed = Go(StorageStep::Compare); !failed.empty()) return failed;
        m_before = LookInside(m_row.place, m_work.copy.isStopped);
        m_copy = LookInside(m_target, m_work.copy.isStopped);
        if (m_work.copy.isStopped) return kCanceled;
        return !m_before.links && IsSame(m_before, m_copy, KeepsDates(m_target)) ? "" : "The folder changed while it was copied";
    }

    std::string Swap() {
        if (std::string problem = Go(StorageStep::Aside); !problem.empty()) return problem;
        ClearAside(m_row.place);
        std::error_code failed;
        fs::create_directory(m_aside, failed);
        if (failed) return PathText(m_aside) + ": " + failed.message();
        std::string problem = WriteWhole(m_aside / ".gitignore", "*\n");
        if (problem.empty()) problem = MakeJunction(m_aside / "link", m_target);
        if (problem.empty() && (IsInUse(m_row.place) || !MoveOnDisk(m_row.place, m_old).empty())) problem = kInUse; // Linux moves also what is in use
        if (problem.empty()) problem = Go(StorageStep::Link);
        if (problem.empty()) problem = MoveOnDisk(m_aside / "link", m_row.place);
        if (!problem.empty()) return problem;
        m_isLinked = true;

        if (problem = Go(StorageStep::Check); !problem.empty()) return problem;
        // Only the old one is counted again. Nobody knew the copy until now, and from now on programs may write there.
        if (!IsSame(LookInside(m_old, m_work.copy.isStopped), m_before, true)) return m_work.copy.isStopped ? kCanceled : "The folder changed while it was moved";
        problem = WhyGitKeeps(m_scope.project, m_row.place);
        if (problem.empty() && !IsSamePath(RealPath(m_row.place), RealPath(m_target))) problem = "The link does not lead to the copy";
        return problem.empty() && m_work.copy.isStopped ? kCanceled : problem;
    }

    const StorageScope& m_scope;
    const StorageRow& m_row;
    StorageWork& m_work;
    fs::path m_target, m_aside, m_old;
    TreeSize m_before, m_copy;
    bool m_isCopied = false, m_isLinked = false;
};

/// The name of the turn. What is shared is one thing for all projects.
std::string TurnOf(const StorageScope& scope, const StorageRow& row) { return row.kind == StorageKind::Shared ? kSharedStorage : NameOfFolder(scope.project); }

} // namespace

std::string StorageText(uint64_t bytes) {
    constexpr const char* kUnits[] = {"KB", "MB", "GB", "TB"};
    if (bytes < 1024) return bytes == 1 ? "1 byte" : std::format("{} bytes", bytes);
    double size = static_cast<double>(bytes) / 1024;
    size_t unit = 0;
    while (size >= 999.95 && unit + 1 < std::size(kUnits)) size /= 1024, ++unit;
    return std::format("{:.1f} {}", size, kUnits[unit]);
}

std::vector<StorageRow> FindStorage(const StorageScope& scope, const std::atomic<bool>& isStopped) {
    Finding finding{scope, isStopped, {}};
    if (scope.project.empty()) return {};
    finding.Search(scope.project, "", 1);
    for (const std::string& each : scope.more) finding.AddNamed(each);
    for (const fs::path& base : BasesOf(scope)) finding.AddBase(base);
    return std::move(finding.rows);
}

void LookAtStorage(const StorageScope& scope, StorageRow& row, const std::atomic<bool>& isStopped) {
    row.size = LookInside(row.files, isStopped);
    if (isStopped) row.noMove = row.noClean = row.noBack = kCanceled; // the size is only of a part
    else JudgeStorage(scope, row); // git after the count, which can take long
}

void JudgeStorage(const StorageScope& scope, StorageRow& row) {
    row.noMove = row.noClean = row.noBack = "";
    row.target = row.kind == StorageKind::Folder ? TargetFor(scope, row).make_preferred() : fs::path();
    if (row.kind == StorageKind::Interrupted) {
        row.noMove = row.noClean = "A move of it was interrupted, and this is the only one. Put it back first";
        row.noBack = IsThere(row.place) ? "Something else is in its place now: " + PathText(row.place) : WhyElsewhere(scope, row);
        return;
    }
    row.noBack = "Nothing of it was put aside";
    row.noClean = WhyNotTouched(scope, row);
    row.noMove = row.noClean.empty() ? WhyNotMoved(scope, row) : row.noClean;
}

StorageResult MoveStorage(const StorageScope& scope, StorageRow row, StorageWork& work) {
    const StorageTurn turn(TurnOf(scope, row));
    if (!turn.IsMine()) return {false, kTurnTaken};
    LookAtStorage(scope, row, work.copy.isStopped);
    if (!row.noMove.empty()) return {false, row.noMove};
    if (IsInUse(row.place)) return {false, kInUse}; // before a long copy, and not only after it
    Moving moving(scope, row, work);
    if (const std::string problem = moving.Take(); !problem.empty()) {
        const std::string left = moving.PutBack();
        return {false, left.empty() ? problem : problem + ". " + left};
    }
    work.step = StorageStep::Delete;
    if (work.onStep) work.onStep(StorageStep::Delete);
    row.kind = StorageKind::Old, row.files = moving.Old();
    std::string problem = WhyElsewhere(scope, row); // right before the delete: the link and the copy are there
    if (problem.empty()) problem = DeleteInside(RealPath(row.files), work.copy.isStopped, work.deleted);
    if (problem.empty()) problem = DeleteOne(row.files);
    ClearAside(row.place);
    return {true, problem.empty() ? "" : "It is moved, and what is left of the old one can be cleaned: " + problem};
}

StorageResult CleanStorage(const StorageScope& scope, StorageRow row, StorageWork& work) {
    const StorageTurn turn(TurnOf(scope, row));
    if (!turn.IsMine()) return {false, kTurnTaken};
    if (IsInUse(row.files)) return {false, kInUse};
    LookAtStorage(scope, row, work.copy.isStopped);
    if (!row.noClean.empty()) return {false, row.noClean};
    const fs::path real = RealPath(row.files);
    work.step = StorageStep::Delete;
    if (work.onStep) work.onStep(StorageStep::Delete);
    std::string problem = DeleteInside(real, work.copy.isStopped, work.deleted);
    if (problem.empty() && (row.kind == StorageKind::Old || row.kind == StorageKind::Rest)) {
        problem = DeleteOne(real);
        if (row.kind == StorageKind::Old) ClearAside(row.place);
        else DeleteOne(real.parent_path()); // only when it is empty
    }
    return {problem.empty(), problem};
}

StorageResult PutStorageBack(const StorageScope& scope, StorageRow row) {
    const StorageTurn turn(TurnOf(scope, row));
    if (!turn.IsMine()) return {false, kTurnTaken};
    const std::atomic<bool> isStopped = false;
    LookAtStorage(scope, row, isStopped);
    if (!row.noBack.empty()) return {false, row.noBack};
    if (std::string problem = MovePatiently(row.files, row.place); !problem.empty()) return {false, problem};
    ClearAside(row.place);
    return {true, ""};
}

} // namespace next
