#pragma once
#include "platform/json_text.h"
#include <memory>
#include <string>

namespace next {

class App;

/// What the editor used of a service in this week and the most that the person lets it use, on the page AI Services. Only a press of
/// the person changes the limit. See docs/specs/ai-services.md, "A limit for the week".
class WeekLimit {
public:
    /// From the cursor to the right, in kWidth. `board` is what the host says, and `unit` such as "pictures", or kDollarUnit.
    void Draw(App& app, const Json& board, const std::string& service, const std::string& kind, const std::string& unit);
    /// If what is counted for this kind of work, or its money, is all that the person lets it use.
    static bool IsReached(const Json& board, const std::string& service, const std::string& kind);
    /// If there is something to say of this service: a limit, or something that it did in this week.
    static bool IsKnown(const Json& board, const std::string& service);
    /// Why no limit can be set now, and the button for it. Nothing when it can.
    static void DrawWhyOff();
    /// "$4.70", "940", "12,345" or "1.23M", which is never more than what it was.
    static std::string NumberText(double number, bool isMoney);
    /// If this is the number of the last press. It is used up then.
    bool TakePress(const std::string& number);
    /// What is on the screen, for a check.
    Json State() const;
    /// Steps stand for the person and what they share is at stake, so nothing is pressed.
    bool isDriven = false;

    static constexpr const char* kDollarUnit = "US$";
    static constexpr float kWidth = 420;

private:
    /// What the host said to the last press. The page may be closed by then.
    struct Said {
        /// Of the button, while the host did not ask for it.
        std::string press;
        std::string problem;
    };

    /// The number that the person types, in the place of what was used.
    void DrawField(App& app, const std::string& service, const std::string& kind, const std::string& unit);
    /// Below 0 takes it away.
    void Set(App& app, const std::string& service, const std::string& kind, double most);

    std::shared_ptr<Said> m_said = std::make_shared<Said>();
    /// The limit that the person types now: its service and kind, and the text.
    std::string m_edited, m_text;
    /// The field was opened just now, so the keys go to it.
    bool m_isNew = false;
};

} // namespace next
