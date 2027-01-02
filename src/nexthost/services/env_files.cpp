#include "nexthost/services/env_files.h"
#include "platform/files.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <deque>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace next::services {
namespace {

constexpr int kDeepest = 3, kMostFiles = 200, kMostFolders = 5000;
constexpr size_t kMostKeys = 200, kLargestFile = 256 << 10, kShortestKey = 8, kLongestKey = 4096;
constexpr std::chrono::seconds kLongestLook{10};

char Small(char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + ('a' - 'A')) : letter; }
/// Without a copy, because the text may be a key.
bool Holds(std::string_view text, std::string_view word) { return !std::ranges::search(text, word, {}, Small).empty(); }
bool Is(std::string_view text, std::string_view word) { return std::ranges::equal(text, word, {}, Small); }

/// A file with variables, and not an example of one.
bool IsEnvFile(std::string_view name) {
    constexpr std::string_view kExamples[] = {"example", "sample", "template", "dist"};
    if (!Is(name, ".env") && !(name.size() > 5 && Is(name.substr(0, 5), ".env."))) return false;
    return std::ranges::none_of(kExamples, [&](std::string_view word) { return Holds(name, word); });
}

/// If a folder with this name may have files of the person, and not of a program that they installed or built.
bool IsOwnFolder(std::string_view name) {
    constexpr std::string_view kForeign[] = {"node_modules", "vendor", "venv", "env", "site-packages", "__pycache__", "build", "dist", "out", "target", "zig-out", "bin", "obj", "thirdparty", "third_party"};
    return !name.empty() && !name.starts_with('.') && std::ranges::none_of(kForeign, [&](std::string_view word) { return Is(name, word); });
}

/// A folder below the one that the person chose: no link, and no submodule or worktree, whose .git is a file.
bool MayEnter(const fs::path& folder) {
    if (!IsOwnFolder(PathText(folder.filename()))) return false;
#ifdef _WIN32
    const DWORD kind = GetFileAttributesW(folder.c_str());
    if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY) || (kind & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    const DWORD git = GetFileAttributesW((folder / ".git").c_str());
    return git == INVALID_FILE_ATTRIBUTES || (git & FILE_ATTRIBUTE_DIRECTORY);
#else
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(folder, ec);
    if (ec || st.type() != fs::file_type::directory) return false;
    const fs::file_status git = fs::symlink_status(folder / ".git", ec);
    return ec || git.type() == fs::file_type::not_found || git.type() == fs::file_type::directory;
#endif
}

/// Reads straight into memory that is cleared, with no buffer between. False for a link, for what is too large and for what does
/// not open.
bool ReadWiped(const fs::path& file, Wiped& bytes) {
#ifdef _WIN32
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION about{};
    bool isRead = GetFileInformationByHandle(handle, &about) && !(about.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && !about.nFileSizeHigh && about.nFileSizeLow <= kLargestFile;
    if (isRead) {
        bytes.text.resize(about.nFileSizeLow);
        DWORD size = 0;
        isRead = ::ReadFile(handle, bytes.text.data(), about.nFileSizeLow, &size, nullptr);
        bytes.text.resize(size); // shorter at most, so it stays where it is
    }
    CloseHandle(handle);
    return isRead;
#else
    const int fd = ::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st{};
    bool isRead = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && static_cast<uint64_t>(st.st_size) <= kLargestFile;
    if (isRead) {
        bytes.text.resize(static_cast<size_t>(st.st_size));
        size_t total = 0;
        while (total < bytes.text.size()) {
            const ssize_t n = ::read(fd, bytes.text.data() + total, bytes.text.size() - total);
            if (n < 0) {
                if (errno == EINTR) continue;
                isRead = false;
                break;
            }
            if (n == 0) break;
            total += static_cast<size_t>(n);
        }
        bytes.text.resize(total);
    }
    ::close(fd);
    return isRead;
#endif
}

std::string_view Trimmed(std::string_view text) {
    constexpr std::string_view kSpace = " \t\r";
    const size_t from = text.find_first_not_of(kSpace);
    return from == std::string_view::npos ? std::string_view() : text.substr(from, text.find_last_not_of(kSpace) - from + 1);
}

bool IsVariable(std::string_view name) {
    const auto isLetter = [](char letter) { return (letter >= 'A' && letter <= 'Z') || (letter >= 'a' && letter <= 'z') || letter == '_'; };
    return !name.empty() && isLetter(name.front()) && std::ranges::all_of(name, [&](char letter) { return isLetter(letter) || (letter >= '0' && letter <= '9'); });
}

std::string_view ValueOf(std::string_view text) {
    text = Trimmed(text);
    if (!text.empty() && (text.front() == '"' || text.front() == '\'')) {
        const size_t end = text.find(text.front(), 1);
        return end == std::string_view::npos ? std::string_view() : text.substr(1, end - 1);
    }
    if (text.starts_with('#')) return {};
    return Trimmed(text.substr(0, std::min(text.find(" #"), text.find("\t#"))));
}

/// The variables of a file. All of it points into its text. The last one of a name counts, as in the programs that read such files.
std::map<std::string_view, std::string_view> VariablesOf(std::string_view text) {
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    std::map<std::string_view, std::string_view> all;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = Trimmed(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.starts_with("export ")) line = Trimmed(line.substr(7));
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        if (const std::string_view name = Trimmed(line.substr(0, equals)); IsVariable(name)) all[name] = ValueOf(line.substr(equals + 1));
    }
    return all;
}

/// If this can be a key, and is not what somebody has to replace.
bool IsKey(std::string_view value) {
    constexpr std::string_view kPlaceholders[] = {"your_", "your-", "changeme", "change_me", "xxxx", "${"};
    if (value.size() < kShortestKey || value.size() > kLongestKey || value.front() == '$' || value.front() == '<') return false;
    if (!std::ranges::all_of(value, [](char letter) { return letter > ' ' && letter <= '~'; })) return false;
    return std::ranges::none_of(kPlaceholders, [&](std::string_view word) { return Holds(value, word); });
}

bool SaysServer(std::string_view name) {
    constexpr std::string_view kWords[] = {"prod", "server", "deploy"};
    return std::ranges::any_of(kWords, [&](std::string_view word) { return Holds(name, word); });
}

const Service* WithVariable(const ServiceList& services, std::string_view name) {
    const auto found = std::ranges::find_if(services, [&](const Service& service) { return std::ranges::contains(service.variables, name, [](const char* each) { return std::string_view(each); }); });
    return found == services.end() ? nullptr : &*found;
}

} // namespace

EnvLook LookForKeys(const fs::path& folder, const ServiceList& services) {
    std::error_code problem;
    if (!folder.is_absolute() || !fs::is_directory(folder, problem)) throw std::runtime_error("There is no such folder. Write its whole path, such as C:/projects/game");
    const auto end = std::chrono::steady_clock::now() + kLongestLook;
    const std::string own = PathText((folder / "").parent_path().filename()); // also when a "/" ends the path
    struct Place {
        fs::path folder;
        /// From the first folder, with "/" at the end.
        std::string from;
        int depth;
    };
    EnvLook look;
    std::vector<std::unique_ptr<Wiped>> values; // of look.keys
    std::deque<Place> places = {{folder, "", 0}};
    for (int folders = 0; !places.empty() && !look.isCut; places.pop_front()) {
        const Place& place = places.front();
        std::vector<std::string> files, inside;
        for (fs::directory_iterator each(place.folder, fs::directory_options::skip_permission_denied, problem), last; !problem && each != last; each.increment(problem)) {
            if (std::chrono::steady_clock::now() > end) look.isCut = true;
            if (look.isCut) break;
            const std::string name = PathText(each->path().filename());
            std::error_code unknown;
            if (IsEnvFile(name)) files.push_back(name);
            else if (place.depth < kDeepest && IsOwnFolder(name) && each->is_directory(unknown)) inside.push_back(name);
        }
        std::ranges::sort(files), std::ranges::sort(inside);
        for (const std::string& name : files) {
            Wiped text;
            if (!ReadWiped(place.folder / PathFrom(name), text)) continue;
            if (look.files == kMostFiles) {
                look.isCut = true;
                break;
            }
            ++look.files;
            for (const auto& [variable, value] : VariablesOf(text.text)) {
                const Service* service = WithVariable(services, variable);
                if (!service) ++look.others;
                else if (!IsKey(value)) ++look.withoutKey;
                else if (look.keys.size() == kMostKeys) look.isCut = true;
                else {
                    size_t same = 0;
                    while (same < values.size() && (look.keys[same].service != service->id || values[same]->text != value)) ++same;
                    values.push_back(std::make_unique<Wiped>());
                    values.back()->text.assign(value);
                    look.keys.push_back({place.from + name, std::string(variable), service->id, same, SaysServer(own) || SaysServer(place.from + name) || SaysServer(variable)});
                }
            }
        }
        for (const std::string& name : inside) {
            const fs::path next = place.folder / PathFrom(name);
            if (!MayEnter(next)) continue;
            if (++folders >= kMostFolders) {
                look.isCut = true;
                break;
            }
            places.push_back({next, place.from + name + "/", place.depth + 1});
        }
    }
    return look;
}

void ReadEnvKey(const fs::path& folder, const std::string& file, const std::string& variable, const Service& service, Wiped& key) {
    // The same rules as for the look, since a request can say any name.
    const fs::path inside = PathFrom(file);
    const bool isKnown = std::ranges::contains(service.variables, std::string_view(variable), [](const char* each) { return std::string_view(each); });
    bool isAllowed = isKnown && folder.is_absolute() && inside.is_relative() && !inside.has_root_path() && IsEnvFile(PathText(inside.filename())) && std::ranges::distance(inside) <= kDeepest + 1;
    fs::path at = folder;
    for (const fs::path& part : inside.parent_path()) at /= part, isAllowed = isAllowed && MayEnter(at);
    if (!isAllowed) throw std::runtime_error(std::format("{} is not in a file that is looked at", variable));
    Wiped text;
    if (!ReadWiped(folder / inside, text)) throw std::runtime_error(std::format("{} could not be read", file));
    const std::map<std::string_view, std::string_view> all = VariablesOf(text.text);
    const auto found = all.find(variable);
    if (found == all.end() || !IsKey(found->second)) throw std::runtime_error(std::format("{} has no key in {} any more", variable, file));
    key.text.assign(found->second);
}

} // namespace next::services
