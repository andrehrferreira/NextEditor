#pragma once
#include "nexthost/part.h"
#include <deque>
#include <set>

namespace next {

/// What the person typed or said, exactly as it came.
struct Sentence {
    long long number = 0;
    std::string text;
    /// "typed", or "voice" when a program wrote down what it heard.
    std::string by;
    int64_t time = 0;
    /// Of that program, from 0 to 1.
    double confidence = 1;

    bool IsHeard() const { return by == "voice"; }
};

/// Words of the person for a conversation of a window. They stand on the bar before they go: until the person sends them, or for the
/// moment that is enough to stop them.
struct SpokenOrder {
    std::string id;
    unsigned long process = 0;
    std::string project;
    std::string session;
    std::vector<Sentence> sentences;
    /// Of the assistant. It is shown and sent apart from the words of the person.
    std::string note;
    /// Only the person sends it. Without this it goes by itself, and then it says that nobody confirmed it.
    bool needsConfirm = true;
    /// When the bar had it on the screen, and when it goes, by SteadySeconds. 0 is not yet.
    double shownAt = 0, goesAt = 0;

    bool IsFor(const SpokenOrder& other) const { return process == other.process && session == other.session; }
};

/// The orders that wait. The assistant says only which sentences go, so what a window gets are the words of the person themselves.
class SpokenOrders {
public:
    /// Throws when too many wait. A sentence that was in an order before needs the person: it was canceled, or goes to two places.
    const SpokenOrder& Add(SpokenOrder order);
    /// The one on the bar, null without one.
    const SpokenOrder* First() const { return m_waiting.empty() ? nullptr : &m_waiting.front(); }
    size_t Count() const { return m_waiting.size(); }
    /// The person sends the one on the bar, with a key or a click, or `isByVoice`. Another id throws: it is not the one that the person read.
    void Confirm(HostBase& host, const std::string& id, bool isByVoice = false);
    void Cancel(const std::string& id);
    /// The bar has drawn it. Only now does its time begin.
    void Show(const std::string& id);
    /// Nobody sees the bar any more.
    void Hide();
    /// Sends the one on the bar when its time is over. While the assistant answers it does not run: the answer can still say more about it.
    void Update(HostBase& host, bool isAnswering);
    /// Whole seconds until the one on the bar goes by itself, 0 while its time does not run.
    int SecondsLeft() const;
    /// What became of orders since the last time, one line for each, for the assistant.
    std::string TakeResults() { return std::exchange(m_results, {}); }
    /// The projects whose window took an order since the last time.
    std::vector<std::string> TakeSent() { return std::exchange(m_sent, {}); }
    /// Why the last one did not reach its window. Empty when it did.
    std::string problem;

private:
    SpokenOrder Take(const std::string& id);
    void Send(HostBase& host, const SpokenOrder& order, bool isConfirmed, bool isByVoice);

    std::deque<SpokenOrder> m_waiting;
    std::string m_results;
    std::vector<std::string> m_sent;
    /// The numbers of the sentences that were in an order.
    std::set<long long> m_given;
    long long m_last = 0;
};

} // namespace next
