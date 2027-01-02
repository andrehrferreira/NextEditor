#pragma once
#include "nexthost/part.h"
#include "nexthost/phone/devices.h"
#include "nexthost/phone/door.h"
#include "nexthost/phone/tailscale.h"
#include <memory>
#include <mutex>
#include <vector>

namespace next {

/// The part of the host that shows the open editors on a page for the phone of the person, and takes their answers and words there.
/// See docs/specs/phone.md.
class Phone : public HostPart {
public:
    std::vector<HostOperation> Operations() override;
    void Open(HostBase& host) override;
    void Update(HostBase& host) override;
    void Describe(Json& status) const override;
    void Close(HostBase&) override { m_door.Close(); }

private:
    struct Waiting;
    /// Requests that arrived, filled by the threads of the connections.
    struct Inbox {
        std::mutex mutex;
        std::vector<std::shared_ptr<PhoneRequest>> requests;
    };

    // What the window of the editor asks
    std::optional<Json> GiveState(HostBase& host, HostCall& call);
    std::optional<Json> MakeCode(HostBase& host, HostCall& call);
    std::optional<Json> Allow(HostBase& host, HostCall& call);
    std::optional<Json> Share(HostBase& host, HostCall& call);
    /// For an agent, which the person told to: it only begins. Each phone still needs the code and the yes of the person.
    std::optional<Json> Start(HostBase& host, HostCall& call);
    std::optional<Json> Forget(HostBase& host, HostCall& call);

    void Listen(HostBase& host);
    PhonePorts Ports() const { return {m_port, m_door.Port()}; }
    /// Keeps if the page is to be given to the other devices, and the port of this computer, which Tailscale knows from then on.
    void Keep();
    /// Does a request as far as it goes now. True when it has its answer.
    bool Advance(HostBase& host, Waiting& waiting);
    void Begin(HostBase& host, Waiting& waiting);
    /// Who asks by its place in the network, empty for this computer. Throws when it is not the person.
    std::string LoginOf(const PhoneRequest& request) const;
    /// A browser has the right code, and waits for the yes of the person in the editor: what is on the screen there can be seen by an
    /// agent too, and its button cannot be pressed by one.
    void Pair(Waiting& waiting, const std::string& login);
    void Answer(HostBase& host, Waiting& waiting);
    void Say(HostBase& host, Waiting& waiting);
    void Stop(HostBase& host, Waiting& waiting);
    /// Asks a window for this request, which goes on when it answered.
    static void Ask(HostBase& host, Waiting& waiting, unsigned long process, const char* method, Json parameters);
    void Renew(HostBase& host);

    std::shared_ptr<Inbox> m_inbox = std::make_shared<Inbox>();
    std::vector<std::shared_ptr<Waiting>> m_waiting;
    PhoneDoor m_door;
    PhoneDevices m_devices;
    /// The browser that waits for the yes, null for none.
    std::shared_ptr<Waiting> m_asking;
    Tailscale m_tailscale;
    /// Why nothing listens.
    std::string m_problem;
    /// In the network of the person, from the settings.
    unsigned short m_port = 0;
    /// The port that this computer had for it last.
    unsigned short m_lastHere = 0;
    /// The person wants the page on the other devices.
    bool m_isGiven = false;
    std::filesystem::path m_kept;
    double m_nextTry = 0;
    /// What the page shows of all the windows. It is made only while a page asks.
    Json m_state;
    /// Of the state. It begins with the time, so a page never has the same one of a host of before.
    long long m_version = 0;
};

} // namespace next
