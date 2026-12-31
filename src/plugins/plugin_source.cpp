#include "plugins/plugin_source.h"
#include "platform/files.h"
#include "platform/web.h"
#include "platform/zip.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <json.hpp>
#include <ranges>

namespace next {
namespace {

using Json = nlohmann::json;

constexpr size_t kLargestText = 4u << 20;
/// Of a whole plugin, as a .zip or as a folder.
constexpr size_t kLargestPlugin = 16u << 20;

std::string Field(const Json& json, const char* name) {
    const auto found = json.find(name);
    return found != json.end() && found->is_string() ? found->get<std::string>() : "";
}

bool IsPlain(std::string_view text) {
    return !text.empty() && std::ranges::all_of(text, [](unsigned char c) { return c < 128 && (std::isalnum(c) || c == '-' || c == '_' || c == '.'); });
}

/// If a path stays inside the folder that it is unpacked to, on Windows.
bool IsInside(const std::string& path) {
    if (path.empty() || path.find_first_of("\\:*?\"<>|") != std::string::npos || path.starts_with('/')) return false;
    for (const auto part : std::views::split(path, '/'))
        if (const std::string_view name(part.begin(), part.end()); name.empty() || name.ends_with('.') || name.ends_with(' ')) return false;
    return true;
}

/// GitHub puts everything in one folder, and people often do the same. Returns that folder, or nothing.
std::string RootOf(const std::map<std::string, std::string>& files) {
    if (files.empty() || files.contains(kPluginManifest)) return "";
    const std::string& first = files.begin()->first;
    const std::string folder = first.substr(0, first.find('/') + 1);
    return std::ranges::all_of(files, [&](const auto& file) { return file.first.starts_with(folder); }) ? folder : "";
}

std::optional<PluginPackage> ReadPackage(const std::map<std::string, std::string>& files, std::string& problem) {
    const std::string root = RootOf(files);
    const auto manifest = files.find(root + kPluginManifest);
    if (manifest == files.end()) return problem = std::format("It is not a plugin: there is no {} at its root", kPluginManifest), std::nullopt;
    std::optional<PluginPackage> package = ReadManifest(manifest->second, problem);
    if (!package) return {};
    if (!files.contains(root + package->entry)) return problem = std::format("{} names {}, which is not there", kPluginManifest, package->entry), std::nullopt;
    for (const auto& [path, text] : files) {
        const std::string name = path.substr(root.size());
        if (name.starts_with('.')) continue; // files for git and GitHub
        if (!IsInside(name)) return problem = std::format("The name of the file {} cannot be used", name), std::nullopt;
        package->files[name] = text;
    }
    return package;
}

std::optional<PluginPackage> UnpackPlugin(std::string_view bytes, std::string& problem) {
    const std::map<std::string, std::string> files = ReadZip(bytes, problem);
    return problem.empty() ? ReadPackage(files, problem) : std::nullopt;
}

/// Reads the manifest of a repository, as it is in its main branch.
WebAnswer ReadManifestOf(const GitHub& github, const std::string& repository) {
    return github.isOff ? WebAnswer{} : ReadWeb(std::format("{}/{}/HEAD/{}", github.raw, repository, kPluginManifest), kLargestText);
}

/// The digits at the start of a text, without zeros before them, and the text after them.
std::string_view TakeNumber(std::string_view& text) {
    const size_t end = std::min(text.find_first_not_of("0123456789"), text.size());
    std::string_view number = text.substr(0, end);
    text.remove_prefix(end);
    number.remove_prefix(std::min(number.find_first_not_of('0'), number.size()));
    return number;
}

bool StartsWithDigit(std::string_view text) { return !text.empty() && text.front() >= '0' && text.front() <= '9'; }

std::string ProblemOf(int status) {
    if (status == 0) return "GitHub did not answer. Check the connection";
    if (status == 403 || status == 429) return "GitHub limits how often it is read. Try again later";
    return std::format("GitHub answered with error {}", status);
}

} // namespace

std::string_view PermissionForEvent(std::string_view event) {
    if (event == "selection") return "text";
    return event == "open" || event == "close" || event == "save" || event == "document" ? "files" : "";
}

std::optional<PluginPackage> ReadManifest(std::string_view text, std::string& problem) {
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object()) return problem = std::format("{} is not valid JSON", kPluginManifest), std::nullopt;
    PluginPackage package;
    package.id = Field(json, "id");
    package.name = Field(json, "name");
    package.description = Field(json, "description");
    package.version = Field(json, "version");
    package.entry = Field(json, "entry");
    if (!IsPlain(package.id) || package.id.starts_with('.') || package.id.ends_with('.')) return problem = std::format("{} needs an \"id\" with only letters, numbers and - _ .", kPluginManifest), std::nullopt;
    if (package.name.empty() || package.version.empty()) return problem = std::format("{} needs a \"name\" and a \"version\"", kPluginManifest), std::nullopt;
    if (!package.entry.ends_with(".py")) return problem = std::format("{} needs an \"entry\", a .py file", kPluginManifest), std::nullopt;
    if (!IsInside(package.entry)) return problem = std::format("{} needs an \"entry\" inside the plugin", kPluginManifest), std::nullopt;
    const Json asked = json.value("permissions", Json::array());
    if (!asked.is_array()) return problem = std::format("The \"permissions\" of {} have to be a list", kPluginManifest), std::nullopt;
    for (const Json& each : asked) {
        const std::string name = each.is_string() ? each.get<std::string>() : each.dump(-1, ' ', false, Json::error_handler_t::replace);
        if (!std::ranges::contains(kPluginPermissions, name, &PluginPermission::name)) return problem = std::format("{} asks for the permission {}, which this editor does not have", kPluginManifest, name), std::nullopt;
        if (!std::ranges::contains(package.permissions, name)) package.permissions.push_back(name);
    }
    return package;
}

bool IsNewerVersion(std::string_view version, std::string_view than) {
    for (std::string_view* each : {&version, &than}) {
        *each = each->substr(0, each->find('+')); // what follows says only how it was built
        if (each->starts_with('v') && StartsWithDigit(each->substr(1))) each->remove_prefix(1);
    }
    if (!StartsWithDigit(version) || !StartsWithDigit(than)) return version != than;
    while (StartsWithDigit(version) || StartsWithDigit(than)) {
        const std::string_view a = TakeNumber(version), b = TakeNumber(than);
        if (a != b) return a.size() != b.size() ? a.size() > b.size() : a > b;
        for (std::string_view* each : {&version, &than})
            if (each->starts_with('.') && StartsWithDigit(each->substr(1))) each->remove_prefix(1);
    }
    return version.empty() || than.empty() ? version.size() < than.size() : version > than; // 2.0-beta comes before 2.0
}

std::string RepositoryOf(std::string_view text) {
    for (const std::string_view start : {"https://", "http://", "www.", "github.com/"})
        if (text.starts_with(start)) text.remove_prefix(start.size());
    const size_t slash = text.find('/');
    if (slash == std::string_view::npos) return "";
    const std::string_view owner = text.substr(0, slash);
    std::string_view name = text.substr(slash + 1);
    name = name.substr(0, name.find_first_of("/?#"));
    if (name.ends_with(".git")) name.remove_suffix(4);
    return IsPlain(owner) && IsPlain(name) ? std::format("{}/{}", owner, name) : "";
}

PluginDownload GitHub::Download(const std::string& repository) const {
    // The manifest comes first: what is not a plugin can be very large.
    const WebAnswer manifest = ReadManifestOf(*this, repository);
    if (manifest.status == 404) return {{}, std::format("There is no public repository with a {} at its root there. A private one can be added as a folder or a .zip", kPluginManifest)};
    if (manifest.status != 200) return {{}, ProblemOf(manifest.status)};
    const WebAnswer answer = ReadWeb(std::format("{}/{}/zip/HEAD", archive, repository), kLargestPlugin);
    if (answer.isTooLarge) return {{}, std::format("The repository is too large for a plugin: more than {} MB", kLargestPlugin >> 20)};
    if (answer.status != 200) return {{}, ProblemOf(answer.status)};
    PluginDownload result;
    result.package = UnpackPlugin(answer.body, result.problem);
    if (result.package) result.package->source = repository;
    return result;
}

NewestPlugins GitHub::ReadNewest(const std::vector<std::string>& repositories) const {
    NewestPlugins newest;
    for (const std::string& repository : repositories) {
        const WebAnswer manifest = ReadManifestOf(*this, repository);
        if (manifest.status == 404) continue; // it is not public anymore, and the plugin still works
        if (manifest.status != 200) {
            newest.problem = ProblemOf(manifest.status);
            break;
        }
        std::string ignored;
        if (std::optional<PluginPackage> package = ReadManifest(manifest.body, ignored)) newest.found[repository] = std::move(*package);
    }
    return newest;
}

std::optional<PluginPackage> ReadPluginZip(const std::filesystem::path& file, std::string& problem) {
    const std::string bytes = ReadFile(file);
    if (bytes.empty()) return problem = "The file could not be opened", std::nullopt;
    std::optional<PluginPackage> package = UnpackPlugin(bytes, problem);
    if (package) package->source = PathText(file.filename());
    return package;
}

std::optional<PluginPackage> ReadPluginFolder(const std::filesystem::path& folder, std::string& problem) {
    std::error_code failure;
    if (!std::filesystem::is_regular_file(folder / kPluginManifest, failure)) return problem = std::format("It is not a plugin: there is no {} in the folder", kPluginManifest), std::nullopt;
    std::map<std::string, std::string> files;
    size_t size = 0;
    for (auto entry = std::filesystem::recursive_directory_iterator(folder, failure); !failure && entry != std::filesystem::recursive_directory_iterator(); entry.increment(failure)) {
        const std::string name = PathText(entry->path().filename());
        if (name.starts_with('.') || name == "__pycache__") { // of git, and what Python makes again
            entry.disable_recursion_pending();
            continue;
        }
        if (!entry->is_regular_file(failure)) continue;
        size += entry->file_size(failure);
        if (failure) break;
        if (size > kLargestPlugin) return problem = std::format("The folder is too large for a plugin: more than {} MB", kLargestPlugin >> 20), std::nullopt;
        files[PathText(entry->path().lexically_relative(folder))] = ReadFile(entry->path());
    }
    if (failure) return problem = "The folder could not be read: " + failure.message(), std::nullopt;
    std::optional<PluginPackage> package = ReadPackage(files, problem);
    if (package) package->source = PathText(folder.filename());
    return package;
}

} // namespace next
