#pragma once
#include "platform/json_text.h"
#include <cstdint>

namespace next {

class App;

/// The conversations of the window and their agents, for the mods: what the column Work shows of them. The words of the
/// person, what an agent was told and what it answered are not in it, because a mod can be from somebody else.
class ModAgents {
public:
    /// Looks a few times a second at most, however many mods ask in each frame.
    const Json& Look(const App& app);
    /// Grows when Look found something else than before.
    int64_t Revision() const { return m_revision; }

private:
    Json m_all = Json::array();
    int64_t m_revision = 1;
    double m_nextLook = 0;
};

} // namespace next
