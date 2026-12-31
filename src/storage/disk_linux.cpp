#include "storage/disk.h"
#include "platform/files.h"
#include "platform/spawn_linux.h"
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <linux/magic.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/vfs.h>
#include <system_error>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Those that linux/magic.h does not have.
constexpr unsigned long kXfs = 0x58465342, kZfs = 0x2FC12FC1, kCifs = 0xFF534D42;

/// The folder itself, or the first one above it that is there.
fs::path ThereOf(fs::path folder) {
    struct stat about{};
    while (stat(folder.c_str(), &about) != 0 && folder != folder.parent_path()) folder = folder.parent_path();
    return folder;
}

/// The kind of the disk, 0 when it does not answer.
unsigned long KindOf(const fs::path& folder) {
    struct statfs about{};
    return statfs(ThereOf(folder).c_str(), &about) == 0 ? static_cast<unsigned long>(about.f_type) & 0xFFFFFFFF : 0;
}

std::string Why() { return std::generic_category().message(errno); }

} // namespace

std::string DiskName(const fs::path& folder) {
    std::error_code problem;
    fs::path at = fs::canonical(ThereOf(folder), problem);
    struct stat own{}, above{};
    if (problem || stat(at.c_str(), &own) != 0) return PathText(folder);
    while (at != at.parent_path() && stat(at.parent_path().c_str(), &above) == 0 && above.st_dev == own.st_dev) at = at.parent_path();
    return PathText(at);
}

std::string WhyNoDisk(const fs::path& folder) {
    const unsigned long kind = KindOf(folder);
    if (kind == NFS_SUPER_MAGIC || kind == SMB_SUPER_MAGIC || kind == SMB2_SUPER_MAGIC || kind == kCifs) return std::format("The disk {} is one of the network, which can go away", DiskName(folder));
    return kind ? "" : std::format("The disk {} is not there", DiskName(folder));
}

std::optional<uint64_t> FreeOnDisk(const fs::path& folder) {
    struct statfs about{};
    if (statfs(ThereOf(folder).c_str(), &about) != 0) return std::nullopt;
    return static_cast<uint64_t>(about.f_bavail) * static_cast<uint64_t>(about.f_bsize);
}

bool KeepsDates(const fs::path& folder) {
    const unsigned long kind = KindOf(folder);
    return kind == EXT4_SUPER_MAGIC || kind == BTRFS_SUPER_MAGIC || kind == TMPFS_MAGIC || kind == OVERLAYFS_SUPER_MAGIC || kind == F2FS_SUPER_MAGIC || kind == kXfs || kind == kZfs;
}

bool IsTemporaryOfSystem(const fs::path& folder) {
    const std::string text = (folder / "").lexically_normal().string();
    return text.starts_with("/tmp/") || text.starts_with("/var/tmp/");
}

std::string PrepareFolder(const fs::path& folder) {
    if (!folder.is_absolute()) return PathText(folder) + " is not a whole path, such as /mnt/cache";
    std::error_code problem;
    fs::create_directories(folder, problem);
    if (problem) return PathText(folder) + " could not be made: " + problem.message();
    const fs::path file = folder / (".next-" + std::to_string(getpid()));
    int written = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (written < 0 && errno != EEXIST) return PathText(folder) + " cannot be written: " + Why();
    CloseDescriptor(written);
    unlink(file.c_str());
    return "";
}

void AskNobodyForDisks() {}

/// A name that no file has. Linux gives it to one socket at a time and takes it back when the editor is gone.
struct StorageTurn::State {
    int socket;
};

StorageTurn::StorageTurn(const std::string& name) : m_state(std::make_unique<State>(socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0))) {
    const std::string whole = std::format("NextEditor-storage-{}-{}", getuid(), name);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    // The name of a project ends with its number, which is what tells two of them apart.
    const size_t room = sizeof address.sun_path - 1, size = std::min(whole.size(), room);
    std::memcpy(address.sun_path + 1, whole.data() + (whole.size() - size), size);
    m_isMine = m_state->socket >= 0 && bind(m_state->socket, reinterpret_cast<const sockaddr*>(&address), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + size)) == 0;
}

StorageTurn::~StorageTurn() { CloseDescriptor(m_state->socket); }

} // namespace next
