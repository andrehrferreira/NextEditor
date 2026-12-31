#include "storage/tree.h"
#include "platform/files.h"
#include "platform/procfs_linux.h"
#include "platform/spawn_linux.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <memory>
#include <string_view>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kStart = 14695981039346656037ull; // FNV-1a

struct CloseFolder {
    void operator()(DIR* folder) const { closedir(folder); }
};
/// Reads a folder, and holds it: what is asked over its descriptor is asked about this folder, whatever has its name meanwhile.
using Folder = std::unique_ptr<DIR, CloseFolder>;

struct Item {
    std::string name;
    struct stat about{};

    bool IsFolder() const { return S_ISDIR(about.st_mode); }
    bool IsLink() const { return S_ISLNK(about.st_mode); }
    uint64_t Bytes() const { return S_ISREG(about.st_mode) ? static_cast<uint64_t>(about.st_size) : 0; }
};

std::string Problem(const fs::path& path, int code = errno) { return PathText(path) + ": " + std::generic_category().message(code); }

/// A folder in the one of `above`. Nothing below the first one is opened through a link.
Folder Open(int above, const char* name, bool followsLink = false) {
    int opened = openat(above, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | (followsLink ? 0 : O_NOFOLLOW));
    DIR* const folder = opened < 0 ? nullptr : fdopendir(opened);
    const int code = errno;
    if (!folder) CloseDescriptor(opened);
    errno = code;
    return Folder(folder);
}

/// The descriptor of an open folder. Linux always has one for it, but its headers allow a system without.
int NumberOf(DIR* folder) {
    const int number = dirfd(folder);
    if (number < 0) std::abort();
    return number;
}

uint64_t Mixed(uint64_t number, const void* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) number = (number ^ static_cast<const unsigned char*>(bytes)[i]) * 1099511628211ull;
    return number;
}

/// All that is in the folder. `problem` says why not.
std::vector<Item> ItemsIn(DIR* folder, const fs::path& path, std::string& problem) {
    std::vector<Item> items;
    while (true) {
        errno = 0;
        const dirent* const each = readdir(folder); // of a folder that only this thread has. NOLINT(concurrency-mt-unsafe)
        if (!each) break;
        Item item{each->d_name};
        if (item.name == "." || item.name == "..") continue;
        if (fstatat(NumberOf(folder), each->d_name, &item.about, AT_SYMLINK_NOFOLLOW) == 0) items.push_back(std::move(item));
        else if (errno != ENOENT) problem = Problem(path / each->d_name); // one that is gone meanwhile is not there
    }
    if (errno) problem = Problem(path);
    return items;
}

void Look(int aboveFolder, const char* name, const fs::path& path, uint64_t above, const std::atomic<bool>& isStopped, TreeSize& size) {
    const Folder folder = Open(aboveFolder, name, aboveFolder == AT_FDCWD);
    std::string problem = folder ? "" : Problem(path);
    const std::vector<Item> items = folder ? ItemsIn(folder.get(), path, problem) : std::vector<Item>();
    if (size.problem.empty()) size.problem = problem;
    int parts = 0; // of a repository without files to work on, which has no .git
    for (const Item& item : items) {
        if (isStopped) return void(size.problem = "it was canceled");
        const uint64_t bytes = item.Bytes(), number = Mixed(above, item.name.c_str(), item.name.size() + 1);
        if (item.name == ".git") size.hasRepository = true;
        if (item.IsLink()) {
            ++size.links;
        } else if (item.IsFolder()) {
            ++size.folders;
            size.names += number;
            parts += item.name == "objects" || item.name == "refs";
            Look(NumberOf(folder.get()), item.name.c_str(), path / item.name, number, isStopped, size);
        } else {
            parts += item.name == "HEAD";
            const timespec& written = item.about.st_mtim;
            ++size.files;
            size.bytes += bytes;
            size.newest = std::max<int64_t>(size.newest, written.tv_sec);
            size.names += Mixed(number, &bytes, sizeof(bytes));
            size.dates += Mixed(Mixed(number, &written.tv_sec, sizeof(written.tv_sec)), &written.tv_nsec, sizeof(written.tv_nsec));
        }
    }
    if (parts == 3) size.hasRepository = true;
}

std::string Delete(DIR* folder, const fs::path& path, const std::atomic<bool>& isStopped, std::atomic<uint64_t>& bytes) {
    std::string problem;
    const std::vector<Item> items = ItemsIn(folder, path, problem);
    if (std::ranges::contains(items, ".git", &Item::name)) return PathText(path) + " is a repository of git";
    for (const Item& item : items) {
        if (isStopped && problem.empty()) problem = "it was canceled";
        const fs::path each = path / item.name;
        if (problem.empty() && item.IsFolder()) {
            const Folder inside = Open(NumberOf(folder), item.name.c_str());
            problem = inside ? Delete(inside.get(), each, isStopped, bytes) : Problem(each);
        }
        if (problem.empty() && unlinkat(NumberOf(folder), item.name.c_str(), item.IsFolder() ? AT_REMOVEDIR : 0) != 0) problem = Problem(each);
        if (!problem.empty()) break;
        bytes += item.Bytes();
    }
    return problem;
}

fs::path ReadLink(const fs::path& link) {
    std::error_code problem;
    const fs::path target = fs::read_symlink(link, problem);
    return problem ? fs::path() : target;
}

} // namespace

TreeSize LookInside(const fs::path& folder, const std::atomic<bool>& isStopped) {
    TreeSize size;
    Look(AT_FDCWD, folder.c_str(), folder, kStart, isStopped, size);
    return size;
}

std::vector<FolderIn> FoldersIn(const fs::path& folder) {
    std::vector<FolderIn> found;
    std::string problem;
    const Folder opened = Open(AT_FDCWD, folder.c_str(), true);
    if (!opened) return found;
    for (const Item& item : ItemsIn(opened.get(), folder, problem)) {
        struct stat about{};
        // A link that leads nowhere may have led to a folder.
        const bool isFolder = item.IsLink() ? fstatat(NumberOf(opened.get()), item.name.c_str(), &about, 0) != 0 || S_ISDIR(about.st_mode) : item.IsFolder();
        if (isFolder) found.push_back({item.name, item.IsLink()});
    }
    return found;
}

std::string DeleteInside(const fs::path& folder, const std::atomic<bool>& isStopped, std::atomic<uint64_t>& bytes) {
    const Folder opened = Open(AT_FDCWD, folder.c_str());
    if (!opened) return errno == ELOOP || errno == ENOTDIR ? PathText(folder) + " is a link now" : Problem(folder);
    if (!IsSamePath(ReadLink(fs::path("/proc/self/fd") / std::to_string(NumberOf(opened.get()))), folder)) return PathText(folder) + " leads to another place now";
    // Windows refuses to delete what a program has open, and Linux would take it away from under it.
    if (IsInUse(folder)) return PathText(folder) + " has files that a program uses";
    return Delete(opened.get(), folder, isStopped, bytes);
}

std::string DeleteOne(const fs::path& path) {
    if (unlink(path.c_str()) == 0) return "";
    return errno == EISDIR && rmdir(path.c_str()) == 0 ? "" : Problem(path);
}

bool IsThere(const fs::path& path) {
    struct stat about{};
    return lstat(path.c_str(), &about) == 0;
}

bool IsLink(const fs::path& path) {
    struct stat about{};
    return lstat(path.c_str(), &about) == 0 && S_ISLNK(about.st_mode);
}

/// A symbolic link, which needs no rights here.
std::string MakeJunction(const fs::path& link, const fs::path& target) { return symlink(target.c_str(), link.c_str()) == 0 ? "" : Problem(link); }

fs::path TargetOf(const fs::path& junction) {
    const fs::path target = ReadLink(junction);
    return target.is_absolute() ? target : fs::path(); // the ones of MakeJunction are whole paths
}

fs::path RealPath(const fs::path& path) {
    std::error_code problem;
    const fs::path real = fs::canonical(path, problem);
    return problem ? fs::path() : real;
}

bool IsSamePath(const fs::path& one, const fs::path& other) {
    const auto whole = [](const fs::path& path) { return (path / "").lexically_normal(); };
    return !one.empty() && !other.empty() && whole(one) == whole(other);
}

/// Linux renames a folder all the same, so the programs themselves are asked. Those of other people do not say it.
bool IsInUse(const fs::path& folder) {
    const std::string real = RealPath(folder).string();
    if (real.empty()) return false;
    const auto isInside = [&](const fs::path& link) {
        const std::string target = ReadLink(link).string();
        return target.starts_with(real) && (target.size() == real.size() || target[real.size()] == '/');
    };
    const fs::path own = fs::path("/proc") / std::to_string(getpid()) / "fd";
    return std::ranges::any_of(AllProcesses(), [&](pid_t process) {
        const fs::path about = fs::path("/proc") / std::to_string(process);
        if (isInside(about / "cwd") || isInside(about / "exe")) return true;
        std::error_code problem;
        for (fs::directory_iterator each(about / "fd", problem), end; !problem && each != end; each.increment(problem))
            if (isInside(each->path()) && (about / "fd" != own || !fs::is_directory(each->path(), problem))) return true; // the folders are the ones that this work reads
        return false;
    });
}

} // namespace next
