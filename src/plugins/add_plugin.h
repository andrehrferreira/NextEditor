#pragma once
#include "platform/later.h"
#include "plugins/plugins.h"
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace next {

class App;

/// What a plugin asks for, a line each. What the person has not given yet is marked.
void DrawPermissions(const std::vector<std::string>& asked, const std::vector<std::string>& given);

/// Dialog that adds a plugin, from a folder, a .zip or a repository of GitHub. It shows what was found and
/// runs nothing before the person confirms.
class AddPlugin {
public:
    void Open() { m_open = true; }
    /// Shows an update that asks for more than the person gave. The plugin of now goes on until the person says yes.
    void Review(PluginPackage update) { m_open = true, m_update = std::move(update); }
    void Draw(App& app);
    /// For checks: closed, ask, reading or review.
    const char* Step() const;
    const std::string& Problem() const { return m_problem; }

private:
    void DrawQuestion(App& app);
    void DrawReview(App& app);
    void Read(App& app);
    void Receive();

    bool m_open = false;
    bool m_visible = false;
    std::string m_text;
    std::string m_problem;
    std::optional<PluginPackage> m_package;
    /// The one that Review was asked to show.
    std::optional<PluginPackage> m_update;
    bool m_isUpdate = false;
    PluginPlace m_place = PluginPlace::Folder;
    Later<PluginDownload> m_reading;
    Later<std::filesystem::path> m_picking;
};

} // namespace next
