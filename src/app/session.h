#pragma once
#include "app/large_texts.h"
#include "platform/host.h"
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;
class Editor;

/// A window by its folder, or by its number when it has none.
struct LastWindow {
    std::filesystem::path folder;
    int number = 1;
};

/// What the editor remembers on this computer, in one folder of the person: the folders opened before and, for each one, the
/// window, the blocks, the tabs, the terminals and the text that was not saved. An empty store remembers nothing, as in a check.
class SessionStore {
public:
    explicit SessionStore(std::filesystem::path store) : m_store(std::move(store)) {}

    /// Folders opened before, the last one first. Those that are gone are left out.
    std::vector<std::filesystem::path> Recent() const;
    /// What the window had that opened or closed last, which the next start opens.
    LastWindow Last() const;
    /// Puts this folder first in the list. A window without one is kept as its number, and only while it is the last one.
    void Remember(const std::filesystem::path& folder, int number) const;

    /// Reads the session of a folder, or of the window with this number that has none. Where the window was comes before the App
    /// exists. A new window without a folder takes over only the text that was not saved.
    void Open(const std::filesystem::path& folder, int number = 1, bool isNew = false);
    /// The file of that folder, empty without a store.
    const std::filesystem::path& File() const { return m_file; }
    std::optional<WindowPlace> Window() const { return m_window; }
    /// The workspace file that the project had, empty without one.
    const std::filesystem::path& Workspace() const { return m_workspace; }
    /// Brings back the blocks, the tabs, their cursors and the text that was not saved.
    void Restore(App& app);
    /// Writes the session when it changed, about once per second. `now` writes it at once. Returns if the file has all of it,
    /// so that nothing is lost when the window closes.
    bool Follow(App& app, double time, bool now = false);

private:
    std::filesystem::path m_store;
    std::filesystem::path m_file;
    LargeTexts m_large;
    /// As it is in the file.
    std::string m_text;
    /// Why it was not written the last time.
    std::string m_problem;
    std::optional<WindowPlace> m_window;
    std::filesystem::path m_workspace;
    /// The place that the log has already.
    std::optional<WindowPlace> m_logged;
    double m_nextLook = 0;
};

/// Gives a new editor of text what its tab kept from the session before.
void RestoreEditor(const std::string& kept, Editor& editor);
/// "left 10, top 20, right 1730, bottom 1212, maximized", for the log.
std::string PlaceText(const WindowPlace& place);

} // namespace next
