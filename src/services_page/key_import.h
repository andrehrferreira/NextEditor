#pragma once
#include "platform/json_text.h"
#include "platform/later.h"
#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace next {

class App;

/// The part of the page AI Services that brings keys from the .env files of a folder. The host reads the files, and only names come
/// here. Each press of a button has a number that is used once, by which the host knows that the person pressed it and no program did.
class KeyImport {
public:
    bool IsOpen() const { return m_isOpen; }
    void Open(const App& app);
    void Draw(App& app);
    /// If this is the number of the last press. It is used up then.
    bool TakePress(const std::string& number);
    /// What is on the screen, for a check. Null while it is closed.
    Json State() const;

private:
    /// What the host said. The page may be closed by then.
    struct Said {
        /// Of the button, while the host did not ask for it.
        std::string press;
        bool isWaiting = false;
        /// The answer to a look is new, so nothing is ticked yet.
        bool isNew = false;
        std::string problem;
        Json found;
        Json kept;
    };

    void Look(App& app);
    void Bring(App& app);
    /// Ticks what is surely meant: the only key of a service that has none, and not one of a server.
    void TickFirst();
    /// The folder and its buttons, of which only the way back is there while the rest `isShut`.
    void DrawFolder(App& app, bool isShut);
    void DrawFound(App& app);
    /// The finds of a service, of which `first` is the first one.
    void DrawService(size_t first);

    bool m_isOpen = false;
    std::string m_folder;
    /// The folder that was looked at, while another one may be typed.
    std::string m_looked;
    Later<std::filesystem::path> m_picking;
    std::shared_ptr<Said> m_said = std::make_shared<Said>();
    /// Service, and the number of its find that comes.
    std::map<std::string, size_t> m_ticked;
};

} // namespace next
