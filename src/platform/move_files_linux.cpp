#include "platform/move_files.h"
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <system_error>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr size_t kAtOnce = 1 << 20;
constexpr const char* kCanceled = "it was canceled";

struct Descriptor {
    int number;
    ~Descriptor() {
        if (number >= 0) close(number);
    }
};

std::string CopyFile(const fs::path& from, const fs::path& to, CopyWork& work) {
    const Descriptor source{open(from.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)};
    struct stat about{};
    if (source.number < 0 || fstat(source.number, &about) != 0) return std::strerror(errno);
    const Descriptor target{open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)};
    if (target.number < 0) return std::strerror(errno);
    std::string block(kAtOnce, '\0');
    while (true) {
        if (work.isStopped) return kCanceled;
        const ssize_t read = ::read(source.number, block.data(), block.size());
        if (read < 0 && errno == EINTR) continue;
        if (read < 0) return std::strerror(errno);
        if (!read) break;
        for (ssize_t done = 0; done < read;) {
            const ssize_t written = write(target.number, block.data() + done, static_cast<size_t>(read - done));
            if (written < 0 && errno != EINTR) return std::strerror(errno);
            if (written > 0) done += written, work.bytes += static_cast<uint64_t>(written);
        }
    }
    // As Windows does, the copy has the time of the file. A disk without permissions refuses the first one, and the copy is whole all the same.
    fchmod(target.number, about.st_mode & 0777);
    const timespec times[] = {about.st_atim, about.st_mtim};
    futimens(target.number, times);
    ++work.files;
    return "";
}

std::string CopyInside(const fs::path& from, const fs::path& to, CopyWork& work);

std::string CopyFolder(const fs::path& from, const fs::path& to, mode_t mode, CopyWork& work) {
    if (mkdir(to.c_str(), 0700) != 0) return std::strerror(errno);
    std::error_code problem;
    for (fs::directory_iterator each(from, problem), end; !problem && each != end; each.increment(problem)) {
        std::error_code unknown;
        const bool isLink = each->is_symlink(unknown), isFolder = each->is_directory(unknown);
        // A link to a folder, one to nothing, and what is no file, such as the socket of a program.
        if ((isLink && isFolder) || (!isFolder && !each->is_regular_file(unknown))) {
            ++work.links;
            continue;
        }
        if (std::string wrong = CopyInside(each->path(), to / each->path().filename(), work); !wrong.empty()) return wrong;
    }
    if (problem) return problem.message();
    chmod(to.c_str(), mode & 0777); // only now, because the folder may be one where nothing can be written
    return "";
}

std::string CopyInside(const fs::path& from, const fs::path& to, CopyWork& work) {
    if (work.isStopped) return kCanceled;
    struct stat about{};
    if (stat(from.c_str(), &about) != 0) return std::strerror(errno);
    if (S_ISDIR(about.st_mode)) return CopyFolder(from, to, about.st_mode, work);
    return S_ISREG(about.st_mode) ? CopyFile(from, to, work) : "it is not a file";
}

/// A copy that is not whole can have folders where nothing can be written, so nothing in them could be deleted.
void OpenFolders(const fs::path& root) {
    std::error_code problem;
    if (!fs::is_directory(fs::symlink_status(root, problem))) return;
    chmod(root.c_str(), 0700);
    for (fs::recursive_directory_iterator each(root, problem), end; !problem && each != end; each.increment(problem)) {
        std::error_code unknown;
        if (fs::is_directory(each->symlink_status(unknown))) chmod(each->path().c_str(), 0700);
    }
}

bool IsThere(const fs::path& path) {
    std::error_code unknown;
    return fs::exists(fs::symlink_status(path, unknown));
}

} // namespace

std::string MoveOnDisk(const fs::path& from, const fs::path& to, bool* isOtherDisk) {
    if (syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return "";
    // Some disks, such as one of the network, do not know that flag.
    if (errno == EINVAL && !IsThere(to) && std::rename(from.c_str(), to.c_str()) == 0) return "";
    const int code = errno;
    if (isOtherDisk) *isOtherDisk = code == EXDEV;
    return std::strerror(code);
}

std::string CopyOnDisk(const fs::path& from, const fs::path& to, CopyWork& work) {
    if (IsThere(to)) return std::strerror(EEXIST);
    std::string problem = CopyInside(from, to, work);
    std::error_code unknown;
    if (!problem.empty()) OpenFolders(to), fs::remove_all(to, unknown);
    return problem;
}

fs::path FreeName(const fs::path& file) {
    std::error_code unknown;
    const bool isFolder = fs::is_directory(file, unknown);
    const std::string name = (isFolder ? file.filename() : file.stem()).string() + " copy", end = isFolder ? "" : file.extension().string();
    for (int number = 1;; ++number) {
        std::string next = name;
        if (number > 1) next += " " + std::to_string(number);
        next += end;
        const fs::path free = file.parent_path() / next;
        if (!IsThere(free)) return free;
    }
}

bool IsWithin(const fs::path& path, const fs::path& folder) {
    std::error_code unknown;
    for (fs::path at = path;; at = at.parent_path()) {
        if (fs::equivalent(at, folder, unknown)) return true;
        if (at == at.parent_path()) return false;
    }
}

} // namespace next
