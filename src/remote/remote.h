#pragma once
#include "remote/channel.h"
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;
struct RemoteCall;
struct RemoteOperation;

/// Scripts in Python and agents that control the editor. They ask through the channel, and what they ask for
/// happens here between two frames, through the same functions that the person uses.
class Remote {
public:
    Remote();
    ~Remote();
    /// Starts to listen, and tells the programs that the editor starts how to find it.
    void Open(App& app);
    /// Does what was asked. Call at the end of each frame, when it is known what is on the screen.
    void EndFrame(App& app);

    int Clients() const { return m_channel.Clients(); }
    /// Closes the editor without asking, once the answers left.
    void CloseSoon() { m_isClosing = true; }

private:
    struct Pending;
    void Begin(const std::shared_ptr<RemoteRequest>& request);
    /// Returns true when it has its answer.
    bool Advance(App& app, Pending& pending);

    RemoteChannel m_channel;
    std::vector<std::unique_ptr<Pending>> m_pending;
    std::vector<std::shared_ptr<RemoteRequest>> m_leaving;
    /// The one that asked to close the editor. Empty when the person did.
    std::shared_ptr<RemoteRequest> m_closer;
    std::optional<std::chrono::steady_clock::time_point> m_closeBy;
    bool m_isClosing = false;
};

} // namespace next
