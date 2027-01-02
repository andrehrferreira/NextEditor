#if !defined(_WIN32)

#include "nexthost/team/replace.h"
#include "platform/files.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <unistd.h>

namespace next::team {
namespace {

namespace fs = std::filesystem;

} // namespace

std::string ToRecycleBin(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(file, ec))) return "File does not exist";
    fs::path dataHome;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) dataHome = xdg;
    else if (const char* home = std::getenv("HOME"); home && *home) dataHome = fs::path(home) / ".local/share";
    else return "HOME is not set";

    const fs::path trashFiles = dataHome / "Trash/files";
    const fs::path trashInfo = dataHome / "Trash/info";
    fs::create_directories(trashFiles, ec);
    fs::create_directories(trashInfo, ec);
    if (ec) return ec.message();

    const fs::path abs = fs::absolute(file, ec);
    std::string base = file.filename().string();
    std::string destName = base;
    for (int i = 1; fs::exists(trashFiles / destName, ec) || fs::exists(trashInfo / (destName + ".trashinfo"), ec); ++i) {
        destName = base + "." + std::to_string(i);
    }

    std::string encoded;
    for (unsigned char c : abs.string()) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') encoded.push_back(static_cast<char>(c));
        else {
            static constexpr char kHex[] = "0123456789ABCDEF";
            encoded.push_back('%');
            encoded.push_back(kHex[c >> 4]);
            encoded.push_back(kHex[c & 0xF]);
        }
    }
    const time_t now = std::time(nullptr);
    struct tm local{};
    ::localtime_r(&now, &local);
    char stamp[32]{};
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02dT%02d:%02d:%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                  local.tm_hour, local.tm_min, local.tm_sec);
    const fs::path infoPath = trashInfo / (destName + ".trashinfo");
    if (std::FILE* f = std::fopen(infoPath.c_str(), "wb")) {
        std::fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", encoded.c_str(), stamp);
        std::fclose(f);
    } else {
        return "Could not write trash metadata";
    }
    fs::rename(file, trashFiles / destName, ec);
    if (ec) {
        fs::remove(infoPath, ec);
        return ec.message();
    }
    return {};
}

struct Place::Handles {};

Place::Place(fs::path folder, const std::string& path) : m_folder(std::move(folder)), m_file(m_folder / PathFrom(path)), m_handles(std::make_unique<Handles>()) {}
Place::~Place() = default;

Place::Is Place::Hold() {
    m_problem.clear();
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(m_file, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        m_problem = ec.message();
        return m_is = Is::kRefused;
    }
    if (st.type() == fs::file_type::symlink) {
        m_problem = "Refusing to replace a symbolic link";
        return m_is = Is::kRefused;
    }
    if (st.type() == fs::file_type::directory) {
        m_problem = "A folder is at this path";
        return m_is = Is::kRefused;
    }
    if (st.type() == fs::file_type::regular) return m_is = Is::kFile;
    return m_is = Is::kFree;
}

void Place::Let() {}

std::string Place::Put(const fs::path& file, const ToBin& toBin) {
    if (m_is != Is::kFree && m_is != Is::kFile) return m_problem = "The place is not held";
    std::error_code ec;
    fs::create_directories(m_file.parent_path(), ec);
    if (m_is == Is::kFile && toBin) {
        if (const std::string err = GiveToBin(toBin); !err.empty()) return m_problem = err;
    }
    fs::rename(file, m_file, ec);
    if (ec) return m_problem = ec.message();
    m_is = Is::kFile;
    return {};
}

std::string Place::Remove(const ToBin& toBin) {
    if (m_is != Is::kFile) return m_problem = "No file is held";
    if (toBin) {
        if (const std::string err = toBin(m_file); !err.empty()) return m_problem = err;
    } else {
        std::error_code ec;
        fs::remove(m_file, ec);
        if (ec) return m_problem = ec.message();
    }
    m_is = Is::kFree;
    return {};
}

bool Place::IsStillThere() const {
    std::error_code ec;
    return fs::is_regular_file(m_file, ec);
}

std::string Place::Programs() const { return {}; }
bool Place::HoldFolders(bool) { return true; }
std::string Place::GiveToBin(const ToBin& toBin) const {
    std::error_code ec;
    const fs::path backup = m_file.parent_path() / (PathText(m_file.stem()) + " (mine)" + PathText(m_file.extension()));
    fs::remove(backup, ec);
    fs::create_hard_link(m_file, backup, ec);
    if (ec) {
        fs::copy_file(m_file, backup, fs::copy_options::overwrite_existing, ec);
        if (ec) return ec.message();
    }
    const std::string err = toBin(backup);
    if (!err.empty()) fs::remove(backup, ec);
    return err;
}
std::string Place::Delete() {
    std::error_code ec;
    fs::remove(m_file, ec);
    return ec ? ec.message() : std::string{};
}
std::string Place::Rename(const fs::path& file, void*) {
    std::error_code ec;
    fs::rename(file, m_file, ec);
    return ec ? ec.message() : std::string{};
}
bool Place::Refuse(Is is, std::string problem) {
    m_is = is;
    m_problem = std::move(problem);
    return false;
}

} // namespace next::team

#endif
