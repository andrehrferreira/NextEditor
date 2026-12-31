#pragma once
#include "platform/json_text.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// All that the bar of the assistant shows. It comes from the host, or in a check from a file:
///
///     {"opens": 1, "isShown": true, "isAsked": false, "microphone": "hearing", "canWrite": true, "problem": "",
///      "projects": [{"process": 12, "session": "…", "project": "Site", "title": "Fix the menu", "state": "working"}],
///      "talk": [{"who": "you", "text": "…"}],
///      "question": {"id": "…", "project": "Site", "title": "…", "detail": "…", "choices": ["Yes", "No"], "isRisky": true},
///      "order": {"id": "…", "project": "Site", "text": "…"}}
///
/// What is not in it is not shown.
struct BarState {
    struct Project {
        unsigned long process = 0;
        std::string session;
        std::string project;
        std::string title;
        /// As the windows say it, such as "working". See docs/specs/messages-between-windows.md.
        std::string state;
    };
    struct Line {
        /// "you" or "assistant".
        std::string who;
        std::string text;
    };
    struct Question {
        std::string id;
        std::string project;
        std::string title;
        std::string detail;
        std::vector<std::string> choices;
        bool isRisky = false;
    };
    /// What the person said for a project, before it goes there.
    struct Order {
        std::string id;
        std::string project;
        std::string text;
        /// What the assistant adds, which are not words of the person.
        std::string note;
    };

    /// Grows each time that something wants the bar on the screen.
    long long opens = 0;
    bool isShown = false;
    /// The person asked for it, so it takes the keyboard and comes over a program in full screen.
    bool isAsked = false;
    /// "off", "listening", "hearing", "muted", or "none" while there is no voice.
    std::string microphone = "none";
    std::vector<Project> projects;
    std::vector<Line> talk;
    std::optional<Question> question;
    std::optional<Order> order;
    /// Somebody answers what is written, so there is a field for it.
    bool canWrite = false;
    std::string problem;
};

/// Nothing when it is not a state.
std::optional<BarState> BarStateFrom(const Json& json);

/// What the person does on the bar, as {"do": "open", ...}.
using BarAct = std::function<void(Json)>;

/// How the last frame came out, for the size of the window and for the checks.
struct BarLook {
    /// Of all of it, in pixels.
    float height = 0;
    /// The part at the top that moves the window: its height, and where the buttons in it begin.
    float grip = 0;
    float gripEnd = 0;
    /// The smallest text in pixels, and the lowest contrast between a text and what is behind it.
    float smallestText = 0;
    float lowestContrast = 0;
};

/// The colours of the bar, which is read from further away than the editor, so each text has a contrast of 7 to 1 or more.
void SetBarColors();
/// Sets the sizes: `scale` is the one of the monitor, and the settings of the editor and of the bar come on top of it.
void SetBarSizes(float scale);
/// Draws the bar over the whole window. `most` is the highest that it can be, and what does not fit is scrolled.
BarLook DrawBar(const BarState& state, float width, float most, bool takesKeyboard, const BarAct& act);

} // namespace next
