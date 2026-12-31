#pragma once
#include "app/editor.h"
#include "plugins/add_plugin.h"
#include "plugins/new_plugin.h"
#include <string>

namespace next {

/// Page of the plugins: the list at the left, and the chosen one at the right.
class PluginsEditor : public Editor {
public:
    explicit PluginsEditor(App&) {}

    const char* Kind() const override { return "Plugins"; }
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string State() const override;

private:
    void DrawList(App& app);
    void DrawGroup(App& app, PluginPlace place);
    void DrawRow(App& app, Plugin& plugin);
    void DrawDetails(App& app);
    void DrawUpdate(App& app, const Plugin& plugin);

    /// Asks before the folder of a plugin goes away.
    void DrawRemoval(App& app);

    /// Gets the new version of a plugin. It is put in its place when it is here, or shown first when it asks for more.
    void BeginUpdate(const App& app, const Plugin& plugin);
    void ReceiveUpdate(App& app);

    AddPlugin m_add;
    NewPlugin m_new;
    /// Id of the one that the person wants to remove.
    std::string m_removing;
    /// The versions were looked for when the page opened.
    bool m_hasLooked = false;
    Later<PluginDownload> m_download;
    /// Id of the plugin that is updated, and why the last update did not come.
    std::string m_updating;
    std::string m_updateProblem;
    std::string m_filter;
    std::string m_selected;
};

} // namespace next
