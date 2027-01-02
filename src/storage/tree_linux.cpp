#if !defined(_WIN32)

#include "storage/tree.h"
#include "platform/files.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <system_error>

namespace next {
namespace {

namespace fs = std::filesystem;

uint64_t Mixed(uint64_t number, const void* bytes, size_t size) {
    for (size_t i = 0; i < size; ++i) number = (number ^ static_cast<const unsigned char*>(bytes)[i]) * 1099511628211ull;
    return number;
}

int64_t ToUnixSeconds(fs::file_time_type t) {
    using namespace std::chrono;
    const auto sctp = time_point_cast<seconds>(t - fs::file_time_type::clock::now() + system_clock::now());
    return sctp.time_since_epoch().count();
}

void Look(const fs::path& folder, uint64_t above, const std::atomic<bool>& isStopped, TreeSize& size) {
    std::error_code ec;
    int parts = 0;
    for (const auto& entry : fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, ec)) {
        if (isStopped) {
            size.problem = "it was canceled";
            return;
        }
        const fs::path namePath = entry.path().filename();
        const std::string name = PathText(namePath);
        const uint64_t number = Mixed(above, name.data(), name.size() + 1);
        if (name == ".git") size.hasRepository = true;

        std::error_code stEc;
        const fs::file_status st = fs::symlink_status(entry.path(), stEc);
        if (stEc) continue;
        if (st.type() == fs::file_type::symlink) {
            ++size.links;
            continue;
        }
        if (st.type() == fs::file_type::directory) {
            ++size.folders;
            size.names += number;
            if (name == "objects" || name == "refs") ++parts;
            Look(entry.path(), number, isStopped, size);
            continue;
        }
        if (name == "HEAD") ++parts;
        const uint64_t bytes = entry.file_size(stEc);
        const auto mtime = entry.last_write_time(stEc);
        const int64_t unixTime = stEc ? 0 : ToUnixSeconds(mtime);
        ++size.files;
        if (!stEc) size.bytes += bytes;
        size.newest = std::max(size.newest, unixTime);
        size.names += Mixed(number, &bytes, sizeof(bytes));
        size.dates += Mixed(number, &unixTime, sizeof(unixTime));
    }
    if (parts == 3) size.hasRepository = true;
    if (ec && size.problem.empty()) size.problem = PathText(folder) + ": " + ec.message();
}

} // namespace

TreeSize LookInside(const fs::path& folder, const std::atomic<bool>& isStopped) {
    TreeSize size;
    if (!IsThere(folder)) return size;
    Look(folder, 14695981039346656037ull, isStopped, size);
    return size;
}

std::vector<FolderIn> FoldersIn(const fs::path& folder) {
    std::vector<FolderIn> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, ec)) {
        std::error_code stEc;
        const fs::file_status st = fs::symlink_status(entry.path(), stEc);
        if (stEc) continue;
        if (st.type() == fs::file_type::directory || st.type() == fs::file_type::symlink) {
            out.push_back({entry.path().filename(), st.type() == fs::file_type::symlink});
        }
    }
    return out;
}

std::string DeleteInside(const fs::path& folder, const std::atomic<bool>& isStopped, std::atomic<uint64_t>& bytes) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (isStopped) return "it was canceled";
        std::error_code stEc;
        const fs::file_status st = fs::symlink_status(entry.path(), stEc);
        if (stEc) return stEc.message();
        if (st.type() == fs::file_type::symlink) {
            if (!fs::remove(entry.path(), stEc) && stEc) return stEc.message();
            continue;
        }
        if (st.type() == fs::file_type::directory) {
            if (entry.path().filename() == ".git") return "refusing to delete a git repository";
            if (const std::string err = DeleteInside(entry.path(), isStopped, bytes); !err.empty()) return err;
            if (!fs::remove(entry.path(), stEc) && stEc) return stEc.message();
            continue;
        }
        const uint64_t size = entry.file_size(stEc);
        if (!fs::remove(entry.path(), stEc) && stEc) return stEc.message();
        bytes += size;
    }
    return ec ? ec.message() : std::string{};
}

std::string DeleteOne(const fs::path& path) {
    std::error_code ec;
    if (!fs::remove(path, ec)) return ec ? ec.message() : PathText(path) + ": does not exist";
    return {};
}

bool IsThere(const fs::path& path) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    return !ec && st.type() != fs::file_type::not_found;
}

bool IsLink(const fs::path& path) {
    std::error_code ec;
    return fs::is_symlink(path, ec);
}

std::string MakeJunction(const fs::path& link, const fs::path& target) {
    std::error_code ec;
    fs::create_directory_symlink(target, link, ec);
    return ec ? ec.message() : std::string{};
}

fs::path TargetOf(const fs::path& junction) {
    std::error_code ec;
    if (!fs::is_symlink(junction, ec)) return {};
    return fs::read_symlink(junction, ec);
}

fs::path RealPath(const fs::path& path) {
    std::error_code ec;
    const fs::path resolved = fs::canonical(path, ec);
    return ec ? fs::path{} : resolved;
}

bool IsSamePath(const fs::path& one, const fs::path& other) {
    const fs::path a = RealPath(one);
    const fs::path b = RealPath(other);
    return !a.empty() && a == b;
}

bool IsInUse(const fs::path& /*folder*/) { return false; }

} // namespace next

#endif
