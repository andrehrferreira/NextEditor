#include "nexthost/services/project_files.h"
#include "nexthost/services/file_kinds.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/secrets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <windows.h>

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

bool IsKeyFile(const std::string& path) {
    static const std::regex rule(R"((^|[\\/])(\.env(rc)?(?![._-](example|sample|template|dist)$)([._-][^\\/]*)?|[^\\/]*\.(env|pem|key|pfx|p12|ppk|jks|keystore|kdbx?|ovpn)|id_(rsa|dsa|ecdsa|ed25519)(_sk)?|\.(npmrc|pypirc|netrc|pgpass|git-credentials|htpasswd)|_netrc|)"
                                 R"(\.?credentials?(\.\w+)?|secrets?\.(json|ya?ml|toml)|(auth|tokens?)\.json|client_secret[^\\/]*\.json|service[-_]?account[^\\/]*\.json|login data|cookies|local state|key4\.db|logins\.json|wallet\.dat)$|[\\/]\.(ssh|aws|gnupg|azure|kube|docker)[\\/])",
                                 std::regex::icase);
    return std::regex_search(path, rule);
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

std::string SaveMade(const fs::path& project, Kind kind, const std::string& to, int number, const std::string& bytes) {
    const std::string format = FormatOf(bytes);
    if (!Makes(kind, format)) throw std::runtime_error(std::format("what came is not {}", ThingOf(kind)));
    // Another program would not open a JPEG with the name of a PNG.
    const std::string own = format == FormatOfName(to) ? to : to.substr(0, to.rfind('.')) + (format == "jpeg" ? ".jpg" : "." + format);
    for (; number < kMostNumbers; ++number) {
        const std::string name = Numbered(own, number);
        const fs::path file = Inside(project, name);
        std::error_code problem;
        fs::create_directories(file.parent_path(), problem);
        const HANDLE opened = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (opened == INVALID_HANDLE_VALUE) {
            const DWORD why = GetLastError();
            if (why == ERROR_FILE_EXISTS || why == ERROR_ALREADY_EXISTS) continue;
            throw std::runtime_error(std::format("Windows error {}", why));
        }
        DWORD written = 0;
        const bool isWhole = WriteFile(opened, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
        if (!isWhole) { // half of a file is none
            FILE_DISPOSITION_INFO goes{TRUE};
            SetFileInformationByHandle(opened, FileDispositionInfo, &goes, sizeof goes);
        }
        CloseHandle(opened);
        if (!isWhole) throw std::runtime_error("the disk did not take all of it");
        return PathText(PathFrom(name).lexically_normal());
    }
    throw std::runtime_error("there are too many files with this name");
}

} // namespace next::services
