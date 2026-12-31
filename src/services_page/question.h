#pragma once
#include "platform/json_text.h"
#include <memory>
#include <string>

namespace next {

class App;

/// The name of its window, which no agent touches.
inline constexpr const char* kServiceQuestion = "##serviceQuestion";

/// What the person is asked before a service is paid: what is made, by which one, and the price as far as it is known. Every window
/// shows it, the first answer counts, and no answer is a no. The words come from the editor and never from a model. See
/// docs/specs/ai-services.md.
class ServiceQuestion {
public:
    void Draw(App& app);

private:
    /// What the host said last. The window may be closed when an answer comes.
    struct Asked {
        Json now = Json::object();
        bool isAsking = false;
        double nextTry = 0;
        /// The question that was answered here, until the host takes it away.
        std::string answered;
        std::string problem;
    };

    void Refresh(App& app);
    void Answer(App& app, const std::string& id, const char* answer);

    std::shared_ptr<Asked> m_asked = std::make_shared<Asked>();
    /// The question on the screen, since when, and the amount that the person set for today.
    std::string m_shown;
    double m_shownAt = 0;
    int m_most = 0;
};

} // namespace next
