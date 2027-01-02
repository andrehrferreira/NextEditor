#pragma once
#include "platform/json_text.h"
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace next {

/// Messages to the window of the bar, besides WM_HOTKEY.
inline constexpr unsigned kFromIcon = 0x8000 + 21; // WM_APP
/// The number that WM_HOTKEY brings for the keys that mute. The other numbers call the bar.
inline constexpr unsigned kMuteKeys = 3;

/// How the person calls the bar from outside of it: keys that work in every program, and an icon beside the clock.
class BarCall {
public:
    /// In a check nothing is asked of Windows. What would be goes to `note`, which can be empty, and `taken` has the keys that
    /// "another program" has.
    struct Check {
        std::function<void(const Json& did)> note;
        std::vector<std::string> taken;
    };

    BarCall();
    ~BarCall();
    BarCall(const BarCall&) = delete;
    BarCall& operator=(const BarCall&) = delete;

    /// `window` gets the messages. With a check the person sees and feels nothing of it.
    void Open(void* window, const Check* check);
    void Close();
    /// Such as "Ctrl+Alt+J", or empty for none. When another program has them, or they are none, the ones of before go on, and
    /// `Problem` says so. True when the problem is another one now.
    bool SetKeys(const std::string& keys);
    /// What the microphone does, on the icon too. While it can be muted, the keys of the bar with Shift do it. True as for SetKeys.
    bool SetMicrophone(const std::string& word, unsigned tint, bool canMute);
    const std::string& Problem() const;
    /// How many things wait for the person, on the icon.
    void SetWaiting(int waiting);
    /// The bar of Windows began again and forgot the icon.
    void ShowAgain();

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace next
