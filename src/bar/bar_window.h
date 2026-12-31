#pragma once
#include "bar/bar_state.h"
#include <filesystem>
#include <memory>
#include <vector>

namespace next {

/// The window of the bar: small, without a frame, over any other program. It is not a Host, which draws all the time and is never
/// smaller than the editor: this one draws only when somebody asks for a frame.
class BarWindow {
public:
    BarWindow();
    ~BarWindow();
    BarWindow(const BarWindow&) = delete;
    BarWindow& operator=(const BarWindow&) = delete;

    /// ImGui has begun already. A hidden one works and draws, and nobody sees it. `scale` is 0 for the one of the monitor.
    bool Open(const std::filesystem::path& root, bool isHidden, float scale);
    /// On the monitor of the mouse. It takes the keyboard only when the person asked for it.
    void Show(bool isAsked);
    void Hide();
    bool IsShown() const;
    /// The sizes again, because a setting changed.
    void Restyle();
    /// Draws once. Returns false when the graphics card is gone.
    bool Frame(const BarState& state, const BarAct& act);
    /// Writes what the last frame drew as a PNG.
    bool Picture(const std::filesystem::path& file);
    const BarLook& Look() const;
    int Width() const;

    /// What the person did with a key or through Windows since the last call.
    std::vector<Json> TakeActs();
    /// The updater closes the bar, and the host opens it again later.
    bool ClosesToReopen() const;

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace next
