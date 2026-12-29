#pragma once
#include <memory>
#include <optional>

namespace next {

class Recorder;

/// Sees that the window stopped answering, from a thread of its own, and has another process write the report of it
/// (WriteHangReport). It ends nothing: the window can still come back, and only the person ends a program.
class Watch {
public:
    Watch();
    ~Watch();
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    /// Begins with the first Beat. From the thread of the window, whose handle this is.
    void Open(Recorder& recorder, void* window);
    /// The window is alive. To call in every frame.
    void Beat();
    /// Seconds that the window stood still, once, after it came back.
    std::optional<int> TakeStill();
    void Close();

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace next
