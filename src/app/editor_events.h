#pragma once
#include "code/text_buffer.h"
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;

/// Something that happened to a file: "open", "close", "save", "document" or "selection", as editor.on names it.
struct EditorEvent {
    std::string name;
    /// The file. Empty for "document" when no file is in front.
    std::string path;
};

/// Sees what happens to the files of the window, for the mods and for the plugins.
class EditorEvents {
public:
    /// A file was saved in the editor.
    void Saved(const std::string& path) { m_saved.push_back(path); }
    /// What happened since the last call. The first one only looks, because what is open then did not happen.
    std::vector<EditorEvent> Take(const App& app);
    /// Nobody listens now, so the next call is the first one again.
    void Forget() { m_seen.reset(), m_saved.clear(); }

private:
    struct Seen {
        std::vector<std::string> files;
        std::string document;
        Position cursor, anchor;
        int revision = 0;
    };

    std::optional<Seen> m_seen;
    std::vector<std::string> m_saved;
};

} // namespace next
