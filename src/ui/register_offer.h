#pragma once
#include "platform/file_types.h"
#include "platform/later.h"
#include <optional>
#include <string>

namespace next {

class App;

/// Offers to put the command "next" in new terminals and "Open with NextEditor" in the Explorer, when the editor opens and
/// Windows has neither. The setting is "windows.register".
class RegisterOffer {
public:
    /// Without this it never looks, as in a check.
    void Open(Registration registration) { m_registration = std::move(registration); }
    /// To call in every frame.
    void Update(App& app);
    /// The question, over the window, while there is one.
    void DrawQuestion(App& app);

private:
    /// Empty when there is nothing to offer any more.
    std::optional<Registration> m_registration;
    /// Windows tells every program about the new PATH, and one that hangs would hold the window.
    Later<std::string> m_registering;
    double m_nextLook = 0;
    bool m_isAsking = false;
};

} // namespace next
