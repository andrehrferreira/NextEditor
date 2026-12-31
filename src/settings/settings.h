#pragma once
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace next {

enum class SettingType { Switch, Number, Choice, Keys, Text };
using SettingValue = std::variant<bool, double, std::string>;

/// One thing that can be changed. The screen of settings is built from these, so declaring one is enough to show it.
struct Setting {
    std::string id;
    std::string title;
    std::string detail;
    SettingType type = SettingType::Switch;
    SettingValue standard;
    double minimum = 0;
    double maximum = 0;
    double step = 1;
    std::string unit;
    std::vector<std::string> options;
    /// Counts only from the file of the user: a folder from somebody else must not decide what an agent may do.
    bool userOnly = false;
    /// Does nothing on this system, so the screen leaves it out.
    bool isHidden = false;
};

struct SettingSection {
    std::string title;
    std::vector<Setting> settings;
};

/// Where a value comes from: the file that comes with the editor, the user, or the open folder. The later ones win.
enum class SettingLayer { Default, Editor, Project };

using SettingValues = std::map<std::string, SettingValue, std::less<>>;
/// What the person changed. Values that are not here come from the layer below.
struct SettingLayers {
    SettingValues editor;
    SettingValues project;
    bool operator==(const SettingLayers&) const = default;
};

/// Settings in three layers: the defaults, from a file that comes with the editor; those of the user, for every folder of
/// this computer; and those of the open folder, which win over both. A workspace file adds values between the last two, which
/// are only read.
///
/// The files hold only what differs. They are written when something changes, and read again
/// when another program changes them.
class Settings {
public:
    /// Reads the list of settings. Returns what is wrong with it, empty when nothing is.
    std::string Declare(const std::filesystem::path& defaults);
    /// Adds settings that are born from another list, such as the shortcuts of the commands.
    void Declare(SettingSection section);
    /// Reads the files of the user and of the open folder. Call after all are declared. An empty path is none.
    void Open(const std::filesystem::path& userFile, const std::filesystem::path& folderFile);
    /// Values for this project from its workspace file, as JSON. They count over those of the user and below those of the
    /// folder. The file can be from somebody else, so a setting that is only of the user is left out. The log says so, with `name`.
    void TakeWorkspace(const std::string& name, const std::string& text);
    /// The same values as JSON, for another such file.
    std::string WorkspaceText() const;
    /// Fixes a value until the editor closes, over all the layers, from "id=value". Returns false when it is not valid.
    bool Force(std::string_view assignment);

    /// Call once per frame. Writes only while `isIdle`, so that a drag does not write a file for each step.
    void Update(double now, bool isIdle);
    /// The next Update looks at the files, however short the last look was ago.
    void LookNow() { m_nextLook = 0; }

    const std::vector<SettingSection>& Sections() const { return m_sections; }
    const Setting* Find(std::string_view id) const;

    // An id that is not declared is a mistake in the code, and ends the editor with a report.
    bool On(std::string_view id) const { return std::get<bool>(Value(id)); }
    float Number(std::string_view id) const { return static_cast<float>(std::get<double>(Value(id))); }
    const std::string& Text(std::string_view id) const { return std::get<std::string>(Value(id)); }
    /// Place of the chosen option in the list.
    int Choice(std::string_view id) const;
    const SettingValue& Value(std::string_view id) const;
    /// The value that a layer sees: its own, or the one from below.
    const SettingValue& ValueIn(SettingLayer layer, const Setting& setting) const;
    /// The value that the workspace file has for it, null when it has none.
    const SettingValue* InWorkspace(const Setting& setting) const;
    SettingLayer Origin(std::string_view id) const;

    SettingValues& Of(SettingLayer layer) { return layer == SettingLayer::Project ? layers.project : layers.editor; }
    const SettingValues& Of(SettingLayer layer) const { return layer == SettingLayer::Project ? layers.project : layers.editor; }
    const std::filesystem::path& Path(SettingLayer layer) const { return FileOf(layer).path; }
    /// Why the file of a layer cannot be read, empty when it can. Nothing is written over such a file.
    const std::string& Problem(SettingLayer layer) const { return FileOf(layer).problem; }

    /// Changes whenever a value does.
    int Version() const { return m_version; }
    /// Changes whenever another program changed one of the files.
    int Reloads() const { return m_reloads; }

    /// Changed freely by the screen. The next Update puts it to use.
    SettingLayers layers;

private:
    struct File {
        std::filesystem::path path;
        /// As it was read, with what this version of the editor does not know.
        std::string text;
        std::string problem;
        std::filesystem::file_time_type time{};
        bool isPending = false;
    };
    const File& FileOf(SettingLayer layer) const { return layer == SettingLayer::Project ? m_folderFile : m_userFile; }
    SettingLayer LayerOf(const File& file) const { return &file == &m_folderFile ? SettingLayer::Project : SettingLayer::Editor; }
    void Read(File& file);
    void Write(File& file);
    void ReadChangedFiles();
    void Apply();

    std::vector<SettingSection> m_sections;
    SettingValues m_values;
    SettingValues m_forced;
    SettingValues m_workspace;
    SettingLayers m_applied;
    File m_userFile;
    File m_folderFile;
    double m_nextLook = 0;
    int m_version = 0;
    int m_reloads = 0;
};

/// The settings of this editor. Everything that can be configured asks here, at the moment it needs the value.
Settings& GetSettings();

} // namespace next
