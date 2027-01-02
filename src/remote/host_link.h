#pragma once
#include "platform/json_text.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace next {

class App;
class Conversation;

/// The line between this window and the host, the one process for all the windows. It starts the host when nobody answers, brings
/// it back when it falls, and puts a newer build in its place. See docs/specs/nexthost.md.
///
/// All that can wait happens on a thread of its own, so a frame of the window never does.
class HostLink {
public:
    struct Places {
        /// Folder of what the editor remembers. Empty for a check that remembers nothing, which has no host.
        std::filesystem::path store;
        /// Values given with --set, which the host gets too.
        std::vector<std::string> forced;
        /// This window is hidden, so the host that it starts ends with it.
        bool isHidden = false;
        /// More arguments for the host that it starts, from a check.
        std::vector<std::string> options;
        /// Called on another thread when a reply is there or the state is another one. For the bar, which sleeps until then.
        std::function<void()> wakes = {};
    };
    enum class State {
        /// The person does not want one, or this window has none.
        Off,
        /// It is being started or looked for.
        Looking,
        On,
        /// It fell too often, or does not start. Nobody starts it until the person says so.
        Stopped,
    };

    HostLink();
    ~HostLink();
    HostLink(const HostLink&) = delete;
    HostLink& operator=(const HostLink&) = delete;

    /// `project` is the name that the host has for this window. The bar gives no folder and no name.
    void Open(const std::filesystem::path& folder, const std::string& project, Places places);
    /// Follows the setting and runs the replies. The bar calls only this one.
    void Follow();
    /// Follow, and tells the host what changed in this window. Call once per frame.
    void Update(App& app);
    /// Tells the host that this window closes. Waits only for a moment.
    void Close();
    /// Why this window closes: "closed", "restart" or "update".
    std::string leaves = "closed";

    State Now() const;
    /// Why it stopped, in words for the person.
    std::string Problem() const;
    /// The person wants it back after it stopped.
    void StartAgain();
    /// The process of the host, 0 while there is none.
    unsigned long Process() const;

    /// Asks the host on another thread. `reply` runs in an Update, with an empty `problem` when it worked. An operation that waits,
    /// such as `events`, holds nobody up.
    void Ask(std::string method, Json parameters, std::function<void(Json answer, std::string problem)> reply);
    /// The person pressed something for the bar of the assistant. It takes the keyboard, which Windows lets it do only after such a press.
    void ShowBar();

private:
    struct Shared;
    struct Since {
        std::string state;
        int64_t time = 0;
    };
    /// The whole state of the window, as the host takes it.
    Json ReportOf(App& app);

    std::shared_ptr<Shared> m_shared;
    /// Since when each conversation and each of its agents does what it does.
    std::map<const Conversation*, Since> m_since;
    /// The states and the questions of the last report.
    std::string m_states;
    [[maybe_unused]] double m_nextLook = 0;
    [[maybe_unused]] double m_nextReport = 0;
};

} // namespace next
