#include "platform/files.h"
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr unsigned long kBetweenTries = 10; // milliseconds
/// Links that lead to links, as far as Linux follows them.
constexpr int kMostLinks = 40;

struct Lock {
    int descriptor;
    fs::path file;
};

/// The file at the end of the links, which is written. The link stays.
fs::path TargetOf(fs::path file) {
    std::error_code problem;
    for (int i = 0; i < kMostLinks && fs::is_symlink(file, problem); ++i) {
        const fs::path next = fs::read_symlink(file, problem);
        if (problem) break;
        file = next.is_absolute() ? next : file.parent_path() / next;
    }
    return file;
}

bool WriteAll(int descriptor, const std::string& text) {
    for (size_t from = 0; from < text.size();) {
        const ssize_t written = write(descriptor, text.data() + from, text.size() - from);
        if (written < 0 && errno != EINTR) return false;
        if (written > 0) from += static_cast<size_t>(written);
    }
    return true;
}

std::string Why() { return std::generic_category().message(errno); }

} // namespace

std::string ReadFile(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), {}};
}

bool IsText(std::string_view bytes) {
    constexpr size_t kLooked = 8000;
    return !bytes.substr(0, kLooked).contains('\0');
}

std::string WriteWhole(const fs::path& file, const std::string& text) {
    std::error_code problem;
    fs::create_directories(file.parent_path(), problem);
    const fs::path target = TargetOf(file);
    struct stat old{};
    const bool isThere = stat(target.c_str(), &old) == 0;
    // A rename would replace also a file that the person protected from writing.
    if (isThere && access(target.c_str(), W_OK) != 0) return Why();
    fs::path unfinished = target;
    unfinished += "." + std::to_string(getpid()) + ".new"; // another editor may be writing the same file
    unlink(unfinished.c_str()); // one that is left of an editor that broke, or that another person put there
    // Until it has the rights of the old one, only the person can open it.
    const int descriptor = open(unfinished.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, isThere ? 0600 : 0666);
    if (descriptor < 0) return "the file cannot be written";
    // The new file is the old one for who reads it: the same rights, and the same owner when Linux allows it.
    if (isThere) {
        [[maybe_unused]] const int owned = fchown(descriptor, old.st_uid, old.st_gid);
        fchmod(descriptor, old.st_mode & 07777);
    }
    const bool isWritten = WriteAll(descriptor, text) && fsync(descriptor) == 0;
    const bool isClosed = close(descriptor) == 0;
    std::string wrong;
    if (!isWritten || !isClosed) wrong = "the file cannot be written";
    else if (rename(unfinished.c_str(), target.c_str()) != 0) wrong = Why();
    if (!wrong.empty()) {
        unlink(unfinished.c_str());
        return wrong;
    }
    // The name is safe on the disk only when its folder is.
    const fs::path folder = target.has_parent_path() ? target.parent_path() : fs::path(".");
    if (const int opened = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); opened >= 0) fsync(opened), close(opened);
    return "";
}

bool CanWriteIn(const fs::path& folder) {
    const fs::path file = folder / (".nexteditor-" + std::to_string(getpid()) + ".tmp");
    const int descriptor = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (descriptor < 0) return false;
    close(descriptor);
    unlink(file.c_str());
    return true;
}

FileTurn::FileTurn(const fs::path& file, unsigned long wait) {
    std::error_code problem;
    fs::create_directories(file.parent_path(), problem);
    fs::path lock = file;
    lock += ".lock";
    for (unsigned long waited = 0; !m_lock && waited <= wait; waited += kBetweenTries) {
        if (waited) std::this_thread::sleep_for(std::chrono::milliseconds(kBetweenTries));
        const int descriptor = open(lock.c_str(), O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (descriptor < 0) continue;
        // Whoever had the turn may have deleted the file between the two calls, and a lock on a file without a name stops nobody.
        struct stat held{}, named{};
        if (flock(descriptor, LOCK_EX | LOCK_NB) == 0 && fstat(descriptor, &held) == 0 && stat(lock.c_str(), &named) == 0 && held.st_ino == named.st_ino && held.st_dev == named.st_dev)
            m_lock = new Lock{descriptor, lock};
        else close(descriptor);
    }
}

FileTurn::~FileTurn() {
    if (auto* const lock = static_cast<Lock*>(m_lock)) {
        unlink(lock->file.c_str()); // while it is still ours
        close(lock->descriptor);
        delete lock;
    }
}

std::string PathText(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path PathFrom(const std::string& text) { return std::u8string(text.begin(), text.end()); }

fs::path LongPath(const fs::path& path) { return path; }

} // namespace next
