#pragma once
#include "platform/json_text.h"
#include "team_page/lending_parts.h"
#include "ui/theme.h"
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace next {

/// The services with a key on the page Team: for each person what they may use of this PC and how much of it they did, what runs for
/// them now, what others lend to this PC, and the history of both. What was asked for is not here, because the host does not give it.
/// See docs/specs/team-network.md.
class LentServices : public LendingParts {
public:
    /// Once in each frame in which the page is drawn: asks for the history that is open.
    void Update(App& app);
    /// The list, or the history in its place. `mine` and `theirs` are of `team.lending`, `people` all to whom this PC can lend.
    /// `changed` is called when a press changed what the host has.
    void Draw(App& app, const Json& mine, const Json& theirs, const Json& people, const std::function<void()>& changed);
    const char* Title() const { return !m_past ? "AI services" : m_past->pc.empty() ? "History of your services" : "What you used"; }
    /// Another one when the buttons are at other places or do other things.
    std::string Sign(const Json& mine, const Json& theirs) const;
    /// For a check.
    Json State() const;
    void Say(const std::string& text) { Line(text, color::kMuted); }
    /// Closes the form and the history.
    void Close() { m_form.reset(), m_past.reset(); }

private:
    /// What one person may use of one service, while it is changed.
    struct Form {
        std::string person, kind, day, week;
        /// It is lent for the first time, so the service can be chosen.
        bool isNew = false;
    };
    /// The history that is open: of this PC when `pc` is empty.
    struct Past {
        std::string pc, name;
        Json lines = Json::array(), sums = Json::array();
        /// Only of this person, empty for all.
        std::string person;
        bool isAsking = false, isKnown = false, showsAll = false;
        double at = 0;
        std::string problem;
    };

    void AskPast(App& app);
    void OpenPast(const std::string& pc, const std::string& name);
    void DrawMine(App& app, const Json& mine, const Json& people, const std::function<void()>& changed);
    void DrawPerson(App& app, const Json& person, const Json& mine, const std::function<void()>& changed);
    void DrawForm(App& app, const Json& all, const Json& rights, const std::function<void()>& changed);
    void DrawNow(App& app, const Json& mine, const std::function<void()>& changed);
    void DrawTheirs(const Json& theirs);
    void DrawPast(const Json& kinds);
    void DrawSums(const Json& kinds);
    void DrawLines(const Json& kinds);
    /// The name of a person or a PC with a button at the right. If it was pressed.
    bool Header(const std::string& name, const char* image, const char* button, bool isOn = true);
    /// A service with what was used of it, and a pencil when `hint` says what it changes. `usedUp` is the hint
    /// of a limit that is reached. If the pencil was pressed.
    bool Service(const std::string& name, const std::string& text, ImU32 tint, const std::string& hint, const char* usedUp);

    std::optional<Form> m_form;
    std::shared_ptr<Past> m_past;
    /// What runs now, and since when it is these: a button that just came is not pressed by a click that was meant for another one.
    std::string m_now;
    double m_nowAt = 0;
};

} // namespace next
