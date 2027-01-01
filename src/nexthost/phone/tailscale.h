#pragma once
#include "nexthost/part.h"
#include <string>

namespace next {

/// The program of Tailscale of this computer, which brings the page to the phones of the person: who they are there, how this
/// computer is named, and if it gives the page. It runs on other threads, and the result is taken on the one of the host.
class Tailscale {
public:
    struct State {
        bool isInstalled = false;
        /// Name of this computer there, such as "studio.tail1234.ts.net". Empty while it is not connected.
        std::string name;
        /// Of the person, such as "ana@example.com". Only requests of this one get an answer.
        std::string login;
        /// It gives the page to the other devices of the person.
        bool isShared = false;
        /// Why it does not work, for the person.
        std::string problem;
        /// Where the person allows it, when Tailscale asks for that first.
        std::string link;
    };

    /// Looks now and then, and soon after Look. `port` is the one of the page, 0 while there is none.
    void Update(HostBase& host, unsigned short port);
    void Look() { m_nextLook = 0; }
    /// Gives the page to the other devices, or stops that.
    void Share(HostBase& host, unsigned short port, bool isOn);
    const State& Now() const { return m_state; }
    bool IsChanging() const { return m_isSharing; }
    std::string Address(unsigned short port) const;

private:
    void Take(HostBase& host);

    State m_state;
    std::function<Json()> m_looking, m_sharing;
    bool m_isSharing = false;
    double m_nextLook = 0;
};

} // namespace next
