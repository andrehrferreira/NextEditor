#pragma once
#include "plugins/plugin_source.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// A folder with a manifest, among the plugins.
struct PluginFolder {
    /// Its name.
    std::string name;
    /// What the manifest says. The files are not read.
    PluginPackage package;
    /// Why it cannot run, empty when it can.
    std::string problem;
    /// Changes when a script or the manifest does.
    uint64_t version = 0;
};

/// The plugins of a folder that has one folder for each.
std::vector<PluginFolder> ReadPluginFolders(const std::filesystem::path& plugins);
/// Writes the files of a package to a folder that does not exist yet. Returns what went wrong, and leaves nothing then.
std::string WritePlugin(const std::filesystem::path& folder, const PluginPackage& package);
/// Writes down, beside the folder of a plugin, where it came from. An empty source forgets it.
std::string WritePluginSource(const std::filesystem::path& folder, const std::string& source);
/// A file that starts the plugin again when it changes. The data that a plugin keeps in its own folder does not.
bool IsPluginCode(const std::filesystem::path& file);
/// A number that differs when a file of code was written, added or taken out, in a folder or for one file.
uint64_t VersionOfCode(const std::filesystem::path& path);

/// A new plugin with one command and one panel. The id comes from the name. Empty, with the reason, when it cannot be made.
std::optional<PluginPackage> MakePlugin(const std::filesystem::path& templates, const std::string& name, std::string& problem);
/// "Word tools" as "word-tools".
std::string PluginIdOf(std::string_view name);

/// The plugins that the person allowed on this computer, and which of them are on. A folder of someone else can bring
/// plugins, and none of them runs before the person says so here.
class PluginPermissions {
public:
    /// An empty file keeps them only until the editor closes.
    void Open(std::filesystem::path file);
    /// On or off. Nothing while the person did not decide.
    std::optional<bool> Of(const std::filesystem::path& folder) const;
    /// Names of kPluginPermissions that the person gave it.
    std::vector<std::string> Given(const std::filesystem::path& folder) const;
    /// Returns what went wrong with the file, empty when nothing did.
    std::string Set(const std::filesystem::path& folder, std::optional<bool> isOn, const std::vector<std::string>& given = {});

private:
    struct Answer {
        bool isOn = false;
        std::vector<std::string> given;
    };

    void Read();

    std::filesystem::path m_file;
    std::map<std::string, Answer> m_known;
};

} // namespace next
