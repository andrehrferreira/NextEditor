#include "nexthost/services/project_files.h"
#include "nexthost/services/file_kinds.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/secrets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace next::services {
namespace {

namespace fs = std::filesystem;

constexpr uintmax_t kLargestPicture = 20 << 20;
constexpr int kMostNumbers = 1000;
/// Where the window keeps the folders that the person trusts. See Assistant.
constexpr const char* kStoreFile = "assistant.json";

/// The same words for the same folder as Assistant uses.
std::string KeyOf(const fs::path& folder) {
    std::string key = PathText(folder.lexically_normal());
    if (key.size() > 1 && key[1] == ':') key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0]))); // a drive has two spellings
    while (key.size() > 3 && key.ends_with('/')) key.pop_back();
    return key;
}

/// The whole path of a file of the project, with every link on the way followed.
fs::path Inside(const fs::path& project, const std::string& name) {
    std::error_code problem;
    const fs::path root = fs::weakly_canonical(project, problem), whole = fs::weakly_canonical(project / PathFrom(name), problem), from = whole.lexically_relative(root);
    if (name.empty() || problem || from.empty() || from.is_absolute() || PathFrom(name).is_absolute() || *from.begin() == ".." || *from.begin() == ".") throw std::runtime_error(std::format("{} is not a file inside of the project. Give its path from the folder of the project", name));
    if (std::ranges::any_of(from, [](const fs::path& part) { return PathText(part).starts_with('.'); }) || PathText(from).contains(':')) throw std::runtime_error(std::format("{} is in a folder of a program, whose name begins with a dot", name));
    return whole;
}

/// "door.png", "door-2.png" and so on.
std::string Numbered(const std::string& to, int number) {
    if (number <= 1) return to;
    const size_t dot = to.rfind('.');
    return std::format("{}-{}{}", to.substr(0, dot), number, to.substr(dot));
}

} // namespace

fs::path TrustedProject(const fs::path& store, const std::string& folder) {
    const fs::path project = PathFrom(folder);
    std::error_code problem;
    if (folder.empty() || !project.is_absolute() || !fs::is_directory(project, problem)) throw std::runtime_error("This needs an open project, because the files go in its folder");
    const Json kept = Json::parse(ReadFile(store / kStoreFile), nullptr, false);
    const Json trusted = kept.is_object() ? kept.value("trusted", Json::array()) : Json::array();
    if (!std::ranges::contains(trusted, Json(KeyOf(project)))) throw std::runtime_error("The person has to trust this folder first, with the command \"Agent: Trust This Folder\" of the window");
    return project;
}

bool IsSameProject(const fs::path& one, const fs::path& other) { return KeyOf(one) == KeyOf(other); }

void CheckPlaces(const fs::path& project, Kind kind, const std::string& to, int count) {
    if (!Makes(kind, FormatOfName(to))) throw std::runtime_error(std::format("The name in `to` has to end in {}", EndsOf(kind)));
    std::error_code problem;
    for (int number = 1; number <= count; ++number)
        if (const std::string name = Numbered(to, number); fs::exists(Inside(project, name), problem)) throw std::runtime_error(std::format("{} is there already, and nothing is written over. Choose another name", name));
}

Work::Picture ReadPicture(const fs::path& project, const std::string& from) {
    const fs::path file = Inside(project, from);
    std::error_code problem;
    const uintmax_t size = fs::file_size(file, problem);
    if (problem) throw std::runtime_error(std::format("There is no file {} in the project", from));
    if (size > kLargestPicture) throw std::runtime_error(std::format("{} is larger than 20 MB", from));
    std::string bytes = ReadFile(file);
    const std::string format = FormatOf(bytes);
    if (!Makes(Kind::Image, format)) throw std::runtime_error(std::format("{} is not a picture in PNG, JPEG or WebP", from));
    return {"image/" + format, std::move(bytes)};
}

std::vector<Work::File> ReadTexts(const fs::path& project, const std::vector<std::string>& names, size_t most) {
    std::vector<Work::File> files;
    uintmax_t all = 0;
    for (const std::string& name : names) {
        const fs::path file = Inside(project, name);
        // Its own name too, because a link can have another one.
        if (IsKeyFile(name) || IsKeyFile(PathText(file))) throw std::runtime_error(std::format("{} is a file for keys or passwords, and those never go to a service", name));
        std::error_code problem;
        const uintmax_t size = fs::file_size(file, problem);
        if (problem) throw std::runtime_error(std::format("There is no file {} in the project", name));
        if (all += size; all > most) throw std::runtime_error(std::format("The files are longer than {} KB together. Give fewer of them", most >> 10));
        std::string text = ReadFile(file);
        if (!IsText(text) || !IsUtf8(text)) throw std::runtime_error(std::format("{} is not a text in UTF-8", name));
        if (HasKey(text)) throw std::runtime_error(std::format("{} has something in it that looks like a key, and those never go to a service", name));
        files.push_back({PathText(PathFrom(name).lexically_normal()), std::move(text)});
    }
    return files;
}

std::string SaveMade(const fs::path& project, Kind kind, const std::string& to, const std::vector<std::string>& files, const std::string& bytes, bool wasCut) {
    const std::string format = FormatOf(bytes);
    if (!Makes(kind, format)) throw std::runtime_error(std::format("what came is not {}", ThingOf(kind)));
    // Another program would not open a JPEG with the name of a PNG.
    const std::string own = format == FormatOfName(to) ? to : to.substr(0, to.rfind('.')) + (format == "jpeg" ? ".jpg" : "." + format);
    for (int number = static_cast<int>(files.size()) + 1; number < kMostNumbers; ++number) {
        const std::string name = Numbered(own, number);
        const fs::path file = Inside(project, name);
        const std::string saved = PathText(PathFrom(name).lexically_normal());
        std::error_code problem;
        fs::create_directories(file.parent_path(), problem);
#ifdef _WIN32
        const HANDLE opened = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (opened == INVALID_HANDLE_VALUE) {
            const DWORD why = GetLastError();
            if (why != ERROR_FILE_EXISTS && why != ERROR_ALREADY_EXISTS) throw std::runtime_error(std::format("Windows error {}", why));
            if (wasCut && !std::ranges::contains(files, saved) && fs::file_size(file, problem) == bytes.size() && ReadFile(file) == bytes) return saved;
            continue;
        }
        DWORD written = 0;
        const bool isWhole = WriteFile(opened, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
        if (!isWhole) { // half of a file is none
            FILE_DISPOSITION_INFO goes{TRUE};
            SetFileInformationByHandle(opened, FileDispositionInfo, &goes, sizeof goes);
        }
        CloseHandle(opened);
        if (!isWhole) throw std::runtime_error("the disk did not take all of it");
#else
        const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd < 0) {
            if (errno != EEXIST) throw std::runtime_error(std::format("POSIX error {}", errno));
            if (wasCut && !std::ranges::contains(files, saved) && fs::file_size(file, problem) == bytes.size() && ReadFile(file) == bytes) return saved;
            continue;
        }
        size_t total = 0;
        bool isWhole = true;
        while (total < bytes.size()) {
            const ssize_t n = ::write(fd, bytes.data() + total, bytes.size() - total);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                isWhole = false;
                break;
            }
            total += static_cast<size_t>(n);
        }
        ::close(fd);
        if (!isWhole) {
            ::unlink(file.c_str());
            throw std::runtime_error("the disk did not take all of it");
        }
#endif
        return saved;
    }
    throw std::runtime_error("there are too many files with this name");
}

std::string TakeMade(const fs::path& project, const std::string& to, int number, const fs::path& made, const std::string& mark, const std::atomic<bool>& isStopped) {
    std::string end = PathText(made.extension());
    std::ranges::transform(end, end.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    const std::string own = to.substr(0, to.rfind('.')) + end;
    const fs::path part = Inside(project, own + "." + mark + ".part");
    std::error_code problem;
    fs::create_directories(part.parent_path(), problem);
    try {
        std::ifstream from(made, std::ios::binary);
        std::ofstream into(part, std::ios::binary | std::ios::trunc);
        std::string block(1 << 20, '\0');
        for (bool isFirst = true; from.read(block.data(), static_cast<std::streamsize>(block.size())), from.gcount() > 0; isFirst = false) {
            if (isStopped) throw std::runtime_error("nobody wants it any more");
            const std::string_view bytes(block.data(), static_cast<size_t>(from.gcount()));
            if (isFirst && end == ".glb" && FormatOf(bytes) != "glb") throw std::runtime_error(std::format("{} is not a 3D model in GLB", PathText(made.filename())));
            into.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        into.close();
        if (!from.eof() || !into || fs::file_size(part) != fs::file_size(made)) throw std::runtime_error("the disk did not take all of it");
        for (; number < kMostNumbers; ++number) {
            const std::string name = Numbered(own, number);
#ifdef _WIN32
            if (MoveFileExW(part.c_str(), Inside(project, name).c_str(), 0)) return PathText(PathFrom(name).lexically_normal());
            if (const DWORD why = GetLastError(); why != ERROR_FILE_EXISTS && why != ERROR_ALREADY_EXISTS) throw std::runtime_error(std::format("Windows error {}", why));
#else
            const fs::path dest = Inside(project, name);
            if (::link(part.c_str(), dest.c_str()) == 0) {
                ::unlink(part.c_str());
                return PathText(PathFrom(name).lexically_normal());
            }
            if (errno != EEXIST) throw std::runtime_error(std::format("POSIX error {}", errno));
#endif
        }
        throw std::runtime_error("there are too many files with this name");
    } catch (const std::exception&) {
        fs::remove(part, problem);
        throw;
    }
}

} // namespace next::services
