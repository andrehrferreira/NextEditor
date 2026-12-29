#pragma once
#include <cfloat>
#include <imgui.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// Gives the window the mouse and the keys of somebody who is not there: the steps of a check, and what an agent does.
///
///   click <place>          press and release the left button; "double" and "right" work the same way
///                          a place is  <x> <y>  or a name that a person reads:  "Save"  "Details/Location"  "Save:2"
///                          "click" and "right" follow the item with this name when it moves
///   drag <place> <place>   press, move and release
///                          "drag-right" and "drag-middle" do it with the other buttons
///                          "press-right" and "release-right" do each half
///   move <place>           move the mouse
///   wheel <notches>        turn the wheel, up is positive
///   hold <key>             press a key and keep it down, until  release <key>
///   key <keys>             for example  key ctrl+z  or  key f2
///   type <text>            type into the focused field
class Hands {
public:
    static bool Knows(std::string_view verb);
    /// Begins one of the steps above. Returns why it cannot be done, empty when it can.
    std::string Begin(const std::string& step);
    /// Moves the mouse one step on, which has to be in every frame. False when it has nothing more to do.
    bool Advance();
    /// The next Advance presses a button here.
    bool WillPress() const;
    ImVec2 Next() const;
    /// Why the last step did not work, once, after Advance returned false. Empty when it did.
    std::string TakeProblem() { return std::exchange(m_problem, {}); }
    /// Releases everything that is still down.
    void LetGo();

private:
    /// A click on an item with a name. The window sees in each frame what the mouse did after the one before, and an item can
    /// move between the two, so each part of the click is looked at after the frame that saw it.
    enum class Click { None, Going, Pressed, Released };
    static constexpr ImVec2 kOutside{-FLT_MAX, -FLT_MAX};

    bool AdvanceClick();
    /// The window saw the release: was it a click on the item?
    bool HasClicked() const;
    void Press(bool isDown);
    void Queue(ImVec2 place, int down);

    /// For one frame. `down` is 1 to press, 0 to release and -1 to leave the button alone.
    struct Move {
        float x = 0;
        float y = 0;
        int down = -1;
        int button = 0;
    };
    std::vector<Move> m_moves;
    /// The item that the mouse goes to, until a button is pressed on it: something else can push it aside meanwhile. Empty for a place in numbers.
    std::string m_item;
    Click m_click = Click::None;
    /// Where the mouse is for the click.
    ImVec2 m_at = kOutside;
    /// What the press took hold of and acts only at the release, 0 for nothing. It can be a part of the item.
    ImGuiID m_grip = 0;
    bool m_isGripItem = false;
    int m_frames = 0;
    std::string m_problem;
    std::vector<ImGuiKey> m_held;
    int m_button = 0;
    /// The button that is down, -1 for none.
    int m_pressed = -1;
};

/// Said in each frame in which an agent uses the mouse and the keys of the window. The steps of a check stand for the person.
void NoteAgentInput();
/// An agent uses them now, or did a moment ago. What only the person may start does nothing then.
bool IsAgentInput();

} // namespace next
