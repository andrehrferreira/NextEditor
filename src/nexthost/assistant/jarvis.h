#pragma once
#include "nexthost/assistant/talk.h"
#include "nexthost/part.h"
#include <deque>

namespace next {

/// The part of the host that keeps the bar of the assistant alive and tells it what to show. See docs/specs/assistant.md.
class Jarvis : public HostPart {
public:
    ~Jarvis() override;
    std::vector<HostOperation> Operations() override;
    void Open(HostBase& host) override;
    void Update(HostBase& host) override;
    void TakeEvent(HostBase& host, const HostEvent& event) override;
    bool IsBusy() const override { return m_talk.IsAnswering(); }
    void Describe(Json& status) const override;
    void Close(HostBase&) override { m_talk.Close(); }

private:
    std::optional<Json> GiveState(HostBase& host, HostCall& call);
    std::optional<Json> ShowBar(HostBase& host, HostCall& call);
    std::optional<Json> HideBar(HostBase& host, HostCall& call);
    std::optional<Json> OpenWindow(HostBase& host, HostCall& call);
    std::optional<Json> Say(HostBase& host, HostCall& call);
    std::optional<Json> Confirm(HostBase& host, HostCall& call);
    std::optional<Json> Cancel(HostBase& host, HostCall& call);
    // The tools of the assistant
    std::optional<Json> GiveLastAnswer(HostBase& host, HostCall& call);
    std::optional<Json> ShowWindow(HostBase& host, HostCall& call);
    std::optional<Json> GiveNews(HostBase& host, HostCall& call);
    std::optional<Json> Tell(HostBase& host, HostCall& call);

    /// Does a sentence that needs no assistant. False for any other.
    bool DoWord(HostBase& host, const std::string& text);
    /// The bar comes to the screen by itself, without the keyboard, for something that the person has to see.
    void ShowNews(HostBase& host);

    void StartBar(HostBase& host);
    /// Looks at how the bar ended.
    void LookAtBar(HostBase& host);
    void Forget();
    /// Makes the state again. The bar that waits gets it only when it is another one.
    void Renew(HostBase& host);
    void Keep(HostBase& host) const;

    /// Of the bar, null while none runs.
    void* m_bar = nullptr;
    unsigned long m_process = 0;
    /// When it fell, in seconds.
    std::deque<double> m_falls;
    bool m_isStopped = false;
    /// The bar closed for an update. It comes back with the first window of the new build, or at this time.
    double m_waitsUntil = 0;
    int m_settings = -1;

    Talk m_talk;
    SpokenOrders m_orders;
    /// The last ones, for `news`.
    std::deque<HostEvent> m_events;

    long long m_opens = 1;
    bool m_isShown = true;
    bool m_isAsked = false;
    Json m_state;
    /// Of the state. It begins with the time, so a bar of the host of before never has the same one.
    long long m_version = 0;
};

} // namespace next
