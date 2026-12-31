#pragma once
#include "platform/later.h"
#include "rulebook/rulebook_program.h"
#include <string>

namespace next {

class App;

/// The rulebook of the open folder: the directives that every AI follows there, and what the project learned. The editor
/// installs it where it is missing and shows it; the program `rulebook` does the rest. The setting is "rulebook.install".
class Rulebook {
public:
    enum class State {
        NoFolder,
        Looking,
        Installed,
        /// The folder has none, and it can be installed.
        Missing,
        Installing,
        /// The editor never puts it in this folder. Reason() says why.
        Refused,
        /// The computer does not have the program.
        NoProgram,
        /// The last try did not work. Reason() says why.
        Failed,
    };

    /// Ends what installs that were cut off left, so before the agents. `store` is the folder of what the editor remembers, empty for none.
    void Open(App& app, const std::filesystem::path& store);
    /// Looks at the folder when it opens, and installs the rulebook as the setting says. To call in every frame.
    void Update(App& app);
    /// The question whether to install it, over the window, while there is one.
    void DrawQuestion(App& app);
    void Install(const App& app);
    /// Looks at the folder again.
    void Look(const App& app);

    State Now() const { return m_state; }
    const std::string& Reason() const { return m_reason; }
    const RulebookProgram& Program() const { return m_program; }

private:
    struct Found {
        RulebookProgram program;
        RulebookFolder folder;
    };
    void Take(App& app, Found found);
    void Take(App& app, const RulebookInstall& install);

    std::filesystem::path m_store;
    Later<Found> m_looking;
    Later<RulebookInstall> m_installing;
    RulebookProgram m_program;
    State m_state = State::NoFolder;
    std::string m_reason;
    bool m_hasLooked = false;
    bool m_isAsking = false;
};

} // namespace next
