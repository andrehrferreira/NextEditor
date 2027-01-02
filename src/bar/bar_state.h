#pragma once
#include "platform/json_text.h"
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// All that the bar of the assistant shows. It comes from the host, or in a check from a file:
///
///     {"opens": 1, "isShown": true, "isAsked": false, "microphone": "hearing", "canWrite": true, "problem": "", "waiting": 0,
///      "projects": [{"process": 12, "session": "…", "project": "Site", "title": "Fix the menu", "state": "working"}],
///      "talk": [{"who": "you", "text": "…"}],
///      "question": {"id": "…", "process": 12, "session": "…", "project": "Site", "title": "…", "detail": "…", "choices": ["Yes", "No"], "isRisky": true, "others": 0},
///      "order": {"id": "…", "project": "Site", "text": "…", "needsConfirm": false, "goesIn": 2},
///      "voiceFiles": {"size": 497, "done": 120, "percent": 24, "from": "github.com", "pieces": [{"name": "…", "licence": "MIT"}], "problem": "", "hasProgram": true}}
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
        /// None when only the window has them.
        std::vector<std::string> choices;
        bool isRisky = false;
        /// Of its window.
        unsigned long process = 0;
        std::string session;
        /// How many more wait.
        int others = 0;
    };
    /// What the person said for a project, before it goes there.
    struct Order {
        std::string id;
        std::string project;
        std::string text;
        /// What the assistant adds, which are not words of the person.
        std::string note;
        /// Only the person sends it. Without this it goes by itself.
        bool needsConfirm = true;
        /// Seconds until then, 0 while its time does not run.
        int goesIn = 0;
    };

    /// What the voice needs and is not on this computer. The sizes are in MB.
    struct VoiceFiles {
        struct Piece {
            std::string name;
            std::string licence;
        };
        int size = 0;
        int done = 0;
        int percent = 0;
        /// The servers that have them, such as "github.com".
        std::string from;
        std::vector<Piece> pieces;
        std::string problem;
        /// Without its program the files are of no use.
        bool hasProgram = true;
    };

    /// Grows each time that something wants the bar on the screen.
    long long opens = 0;
    bool isShown = false;
    /// The person asked for it, so it takes the keyboard and comes over a program in full screen.
    bool isAsked = false;
    /// "listening", "hearing", "muted", "starting", "stopped", "no-microphone", "missing", "downloading", "unpacking", or "none" while
    /// there is no voice.
    std::string microphone = "none";
    std::vector<Project> projects;
    std::vector<Line> talk;
    std::optional<Question> question;
    std::optional<Order> order;
    std::optional<VoiceFiles> voiceFiles;
    /// Somebody answers what is written, so there is a field for it.
    bool canWrite = false;
    std::string problem;
    /// How many things wait for the person, for the icon beside the clock. It counts while the bar is hidden too.
    int waiting = 0;
};

/// Nothing when it is not a state.
std::optional<BarState> BarStateFrom(const Json& json);

/// What the microphone does, in one or two words, and the colour of its dot.
struct MicrophoneWord {
    std::string text;
    unsigned tint = 0;
    /// A press or the keys mute it.
    bool canMute = false;
};
MicrophoneWord WordOfMicrophone(const BarState& state);

/// What the person does on the bar, as {"do": "open", ...}.
using BarAct = std::function<void(Json)>;

/// How the last frame came out, for the size of the window and for the checks.
struct BarLook {
    /// Of all of it, in pixels.
    float height = 0;
    /// The part at the top that moves the window: its height, and where the buttons in it begin.
    float grip = 0;
    float gripEnd = 0;
    /// Where the button of the microphone is in it.
    float holeFrom = 0;
    float holeEnd = 0;
    /// The smallest text in pixels, and the lowest contrast between a text and what is behind it.
    float smallestText = 0;
    float lowestContrast = 0;
    /// The whole order is on the screen, and not only a part of it.
    bool isOrderWhole = false;
};

/// The colours of the bar, which is read from further away than the editor, so each text has a contrast of 7 to 1 or more.
void SetBarColors();
/// Sets the sizes: `scale` is the one of the monitor, and the settings of the editor and of the bar come on top of it.
void SetBarSizes(float scale);
/// Draws the bar over the whole window. `most` is the highest that it can be, and what does not fit is scrolled.
BarLook DrawBar(const BarState& state, float width, float most, bool takesKeyboard, const BarAct& act);

} // namespace next
