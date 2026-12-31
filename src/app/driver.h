#pragma once
#include "app/hands.h"
#include <string>
#include <vector>

namespace next {

class App;

/// Plays steps given with --step, one after the other, to check the editor without a person:
///
///   run <command id>       run a command of the list
///   click, drag, key, type and the others of app/hands.h
///   open <path>            open a file
///   wait <frames>          with more than 5000 it only keeps the window open, at the pace of a monitor
///   later <seconds>        move the clock of the window, as when the person left it like this for so long
///   until <text>           wait until the state contains the text, or until a number is there with "name">=5, at most a minute
///   watch <text>           look at the state in each frame from now on: an "until" for the same text also takes what was there and is over
///   see <name>             wait until something on the window has this name, as a place without its quotes, at most a minute
///   break <kind>           crash the editor: memory, exception, stack or abort
///   hang <seconds>         hold the thread of the window for so long
///   keyboard <language>    use the keyboard of this language, as 0416 for Brazil, if Windows has it for this person
///   scan <place>           press Ctrl and the key at this place of the keyboard, as 29 for the one left of 1
///   shot <file.png>        save the window
///   lose-card              do what a reset of the graphics card does to the window
///   frames                 print how many frames there were since the last time, their seconds, and the milliseconds of the longest and the middle one
///   state                  print the state as one line of JSON
///   names                  print the names that can be a place, as one line of JSON
class Driver {
public:
    explicit Driver(std::vector<std::string> steps);
    /// Call once per frame. Closes the program after the last step, without asking about unsaved work.
    void Advance(App& app);
    /// The step that plays waits, and nothing has changed for a moment, so the window can rest between two frames.
    bool Rests() const { return m_rests; }
    /// How many milliseconds the frame took, without the wait for the screen.
    void NoteFrame(float took) { m_took.push_back(took); }

private:
    void Start(App& app, const std::string& step);
    void PrintFrames();

    std::vector<std::string> m_steps;
    Hands m_hands;
    size_t m_next = 0;
    int m_wait = 5;
    bool m_rests = false;
    std::string m_until;
    std::string m_watched;
    bool m_hasSeenIt = false;
    std::string m_see;
    double m_giveUp = 0;
    /// The state at the last look of an "until", and when it was another one or the step began.
    std::string m_state;
    double m_changed = 0;
    std::vector<float> m_took;
    double m_tookSince = 0;
};

} // namespace next
