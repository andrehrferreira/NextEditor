#pragma once
#include "nexthost/part.h"
#include <deque>

namespace next {

/// What the person typed or said, exactly as it came.
struct Sentence {
    long long number = 0;
    std::string text;
    /// "typed".
    std::string by;
    int64_t time = 0;
};

/// Words of the person for a conversation of a window. They wait on the bar until the person sends them.
struct SpokenOrder {
    std::string id;
    unsigned long process = 0;
    std::string project;
    std::string session;
    std::vector<Sentence> sentences;
    /// Of the assistant. It is shown and sent apart from the words of the person.
    std::string note;
};

/// The orders that wait. The assistant says only which sentences go, so what a window gets are the words of the person themselves.
class SpokenOrders {
public:
    /// Throws when too many wait.
    std::string Add(SpokenOrder order);
    /// The one on the bar, null without one.
    const SpokenOrder* First() const { return m_waiting.empty() ? nullptr : &m_waiting.front(); }
    /// The person sends the one on the bar. Another id throws: it is not the one that the person read.
    void Confirm(HostBase& host, const std::string& id);
    void Cancel(const std::string& id);
    /// What became of orders since the last time, one line for each, for the assistant.
    std::string TakeResults() { return std::exchange(m_results, {}); }
    /// Why the last one did not reach its window. Empty when it did.
    std::string problem;

private:
    SpokenOrder Take(const std::string& id);

    std::deque<SpokenOrder> m_waiting;
    std::string m_results;
    long long m_last = 0;
};

} // namespace next
