#pragma once
#include "nexthost/part.h"
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace next {

/// Seconds since 1970.
int64_t Now();
/// Seconds of a clock that nobody changes.
double SteadySeconds();

/// The windows that are open, as they reported, and what happened in them since the report before.
class HostWindows {
public:
    explicit HostWindows(std::function<void(HostEvent)> publish) : m_publish(std::move(publish)) {}
    ~HostWindows();
    HostWindows(const HostWindows&) = delete;
    HostWindows& operator=(const HostWindows&) = delete;

    const std::vector<HostWindow>& All() const { return m_windows; }
    /// The bar is open, and not only windows.
    bool HasOther(HostRole role) const;

    /// A program says that it is here. Throws when it ended already.
    void Hello(unsigned long process, HostRole role, const Json& parameters);
    void Report(unsigned long process, const Json& report);
    /// It says that it closes, and `why`: "closed", "restart" or "update".
    void Bye(unsigned long process, const std::string& why);
    /// Lets go of the programs that ended. A window that ended without a word crashed.
    void LookAtEnded();
    /// Handles of the programs, which Windows signals when one ends.
    std::vector<void*> Handles() const;

    Json Saved() const;
    /// Takes those of before that are still open. The host may have ended, and they did not.
    void Restore(const Json& saved, const std::function<bool(unsigned long process)>& isWindow);

private:
    struct Known {
        void* handle = nullptr;
        HostRole role = HostRole::Window;
    };
    /// Holds the process, so that Windows does not give its number to another one.
    bool Hold(unsigned long process, HostRole role);
    void Forget(unsigned long process, const char* kind, const std::string& text);
    void Compare(const HostWindow& window, const HostConversation* before, const HostConversation* now);

    std::function<void(HostEvent)> m_publish;
    std::vector<HostWindow> m_windows;
    std::map<unsigned long, Known> m_known;
};

} // namespace next
