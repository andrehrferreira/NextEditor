#pragma once
#include "platform/json_text.h"
#include "team_page/lending_parts.h"
#include "team_page/lent_services.h"
#include "team_page/team_question.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace next {

class App;

/// The graphics card on the page Team: what this PC lends to whom and what is on its card for them, what others lend to it, and the
/// history of both. What a model was made from is not here, because the host does not give it. See docs/specs/team-network.md.
class TeamLending : public LendingParts {
public:
    /// Once in each frame: asks the host, but only while the page is drawn.
    void Update(App& app);
    /// The list, or the history in its place.
    void Draw(App& app);
    const char* Title() const { return !m_past ? "Graphics card" : m_past->pc.empty() ? "History of this PC" : "What you used"; }
    /// Another one when the buttons are at other places or do other things.
    std::string Sign() const;
    /// For a check.
    Json State() const;
    /// The services with a key, a section of their own.
    LentServices services;
    void DrawServices(App& app);

private:
    struct Known {
        Json mine = Json::object(), others = Json::array(), asked = Json::array(), services = Json::array();
        bool isAsking = false, isKnown = false;
        double at = 0;
        std::string problem;
    };
    /// What one person may use, while it is changed.
    struct Form {
        std::string person, day, week;
        /// Which choice: minutes, or nothing.
        int gets = 0;
    };
    /// The history that is open: of this PC when `pc` is empty.
    struct Past {
        std::string pc, name;
        Json lines = Json::array(), sums = Json::array();
        bool isAsking = false, isKnown = false, showsAll = false;
        double at = 0;
        std::string problem;
    };

    void Ask(App& app);
    void AskPast(App& app);
    /// A press changed what the host has: the list is asked for at once.
    std::function<void(const Json&)> AfterPress();
    void OpenPast(const std::string& pc, const std::string& name);
    void DrawMine(App& app, const Json& mine);
    void DrawPerson(const App& app, const Json& person, double most);
    void DrawForm(App& app, double most);
    void DrawNow(App& app, const Json& now);
    void DrawOthers(const Json& others);
    void DrawAsked(App& app, const Json& asked);
    void DrawPast();
    void DrawLines(const Past& past);
    void DrawSums(const Json& sums);

    std::shared_ptr<Known> m_known = std::make_shared<Known>();
    std::optional<Form> m_form;
    std::shared_ptr<Past> m_past;
    int m_drawnIn = -2;
};

} // namespace next
