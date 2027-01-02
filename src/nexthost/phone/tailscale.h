#pragma once
#include "nexthost/part.h"
#include <string>

namespace next {

/// Where the page is: in the network of the person, and on this computer, where another program can have the same one.
struct PhonePorts {
    unsigned short outside = 0;
    /// 0 while nothing listens.
    unsigned short here = 0;
};

/// The program of Tailscale of this computer, which brings the page to the phones of the person: who they are there, how this
/// computer is named, and if it gives the page. It runs on other threads, and the result is taken on the one of the host.
class Tailscale {
public:
    struct State {
        bool isInstalled = false;
        /// It is there and not connected.
        bool canStart = false;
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

    /// Looks now and then, and soon after Look. With `keeps` it gives the page again when that ended,
    /// such as after a start with another port.
    void Update(HostBase& host, PhonePorts ports, bool keeps);
    void Look() { m_nextLook = 0; }
    /// Gives the page to the other devices, or stops that. Connects Tailscale first when it is off.
    void Share(HostBase& host, PhonePorts ports, bool isOn);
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
