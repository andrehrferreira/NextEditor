#pragma once
#include "platform/host.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;
class Editor;

/// What the editor remembers on this computer, in one folder of the person: the folders opened before and, for each one, the
/// window, the blocks, the tabs, the terminals and the text that was not saved. An empty store remembers nothing, as in a check.
class SessionStore {
public:
    explicit SessionStore(std::filesystem::path store) : m_store(std::move(store)) {}

    /// Folders opened before, the last one first. Those that are gone are left out.
    std::vector<std::filesystem::path> Recent() const;
    /// Puts this folder first in the list.
    void Remember(const std::filesystem::path& folder) const;

    /// Reads the session of a folder. Where the window was comes before the App exists.
    void Open(const std::filesystem::path& folder);
    /// The file of that folder, empty without a store.
    const std::filesystem::path& File() const { return m_file; }
    std::optional<WindowPlace> Window() const { return m_window; }
    /// Brings back the blocks, the tabs, their cursors and the text that was not saved.
    void Restore(App& app) const;
    /// Writes the session when it changed, about once per second. `now` writes it at once. Returns if the file has all of it,
    /// so that nothing is lost when the window closes.
    bool Follow(App& app, double time, bool now = false);

private:
    std::filesystem::path m_store;
    std::filesystem::path m_file;
    /// As it is in the file.
    std::string m_text;
    /// Why it was not written the last time.
    std::string m_problem;
    std::optional<WindowPlace> m_window;
    /// The place that the log has already.
    std::optional<WindowPlace> m_logged;
    double m_nextLook = 0;
};

/// Gives a new editor of text what its tab kept from the session before.
void RestoreEditor(const std::string& kept, Editor& editor);
/// "left 10, top 20, right 1730, bottom 1212, maximized", for the log.
std::string PlaceText(const WindowPlace& place);

} // namespace next
