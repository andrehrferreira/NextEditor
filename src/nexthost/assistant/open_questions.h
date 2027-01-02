#pragma once
#include "nexthost/part.h"
#include <optional>

namespace next {

/// A question of a conversation that waits for the person, as its window reported it.
struct OpenQuestion {
    unsigned long process = 0;
    std::string project;
    std::string session;
    HostQuestion asked;
    /// It grows when an answer did not arrive, so that a second press is not taken for the first one.
    int tries = 0;
    /// Its window is being asked to take an answer, or took one and did not report since.
    bool isAnswered = false;

    /// Another one for each question of each conversation, and for each try.
    std::string Id() const;
};

/// The questions of all the windows, the one that waits longest first. Only what the person does on the bar answers one: no tool of a
/// model comes here.
class OpenQuestions {
public:
    /// Takes the ones of the reports. Gives the last one that came and that the person does not have in front in its window.
    std::optional<OpenQuestion> Update(const std::vector<HostWindow>& windows);
    /// The one on the bar, null without one.
    const OpenQuestion* First() const;
    /// How many wait besides that one.
    size_t Others() const;
    /// Since when it is on the bar, by SteadySeconds.
    double Since() const { return m_since; }
    /// The window looks at the question again before it takes the answer. Another id than the one on the bar throws.
    void Answer(HostBase& host, const std::string& id, int choice);
    /// Puts the one on the bar behind the others.
    void Later(const std::string& id);
    /// Why the last answer did not reach its window. Empty when it did.
    std::string problem;

private:
    OpenQuestion& Take(const std::string& id);
    void LookAtFirst();

    std::vector<OpenQuestion> m_open;
    std::string m_first;
    double m_since = 0;
    /// What was open before this host began is no news.
    bool m_hasLooked = false;
};

} // namespace next
