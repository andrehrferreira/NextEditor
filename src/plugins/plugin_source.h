#pragma once
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// File at the root of a folder, repository or .zip that says that it is a plugin.
inline constexpr const char* kPluginManifest = "plugin.json";

/// Something that the editor gives to a plugin only when the plugin asks for it in its manifest, and the person says yes.
struct PluginPermission {
    const char* name;
    /// What the person reads.
    const char* meaning;
};

inline constexpr PluginPermission kPluginPermissions[] = {
    {"files", "Is told which files you open, save, close and look at"},
    {"text", "Is told each time you write or select in a file, and can follow what you write"},
};

/// The permission that an event of the editor needs. Empty for one that says nothing about the person, and for an unknown one.
std::string_view PermissionForEvent(std::string_view event);

/// What a plugin says about itself in its manifest, and where it came from.
struct PluginPackage {
    std::string id;
    std::string name;
    std::string description;
    std::string version;
    /// The file that runs, in Python.
    std::string entry;
    /// Names of kPluginPermissions that it asks for.
    std::vector<std::string> permissions;
    /// owner/name on GitHub, or the name of the .zip or folder. Empty for one that was made here.
    std::string source;
    /// Every file by its path in the plugin, the manifest too. Empty while only the manifest is known.
    std::map<std::string, std::string> files;
};

/// If a source is a repository, and not a .zip or a folder.
inline bool IsRepository(std::string_view source) { return source.contains('/'); }

/// Reads a manifest. Empty, with the reason in `problem`, when something is missing or wrong.
std::optional<PluginPackage> ReadManifest(std::string_view text, std::string& problem);

/// If a version comes after another one: 1.10 after 1.9, and 2.0 after 2.0-beta. Two texts without numbers only differ.
bool IsNewerVersion(std::string_view version, std::string_view than);

/// Owner and name from an address of GitHub or from owner/name. Empty when the text is neither.
std::string RepositoryOf(std::string_view text);

/// A plugin that was read, or why it could not be.
struct PluginDownload {
    std::optional<PluginPackage> package;
    std::string problem;
};

/// What the repositories have now.
struct NewestPlugins {
    /// The manifests by repository. One that cannot be used is not there.
    std::map<std::string, PluginPackage> found;
    /// Why GitHub could not be read.
    std::string problem;
};

/// Where the repositories are read. The checks use a server of their own on this computer.
struct GitHub {
    std::string raw = "https://raw.githubusercontent.com";
    std::string archive = "https://codeload.github.com";
    bool isOff = false;

    /// Downloads a repository as a .zip. Waits for the network.
    PluginDownload Download(const std::string& repository) const;
    /// Reads only the manifests. Waits for the network, and stops when it does not answer.
    NewestPlugins ReadNewest(const std::vector<std::string>& repositories) const;
};

std::optional<PluginPackage> ReadPluginZip(const std::filesystem::path& file, std::string& problem);
std::optional<PluginPackage> ReadPluginFolder(const std::filesystem::path& folder, std::string& problem);

} // namespace next
