#pragma once
#include "nexthost/assistant/phrase.h"
#include "nexthost/part.h"
#include <map>
#include <string>
#include <vector>

namespace next {

/// What happened, in sentences that the program writes by itself, so that they cost no tokens. See docs/specs/assistant.md.
class News {
public:
    /// How the person wants to hear of one kind, by its setting.
    enum class Way { Off, Number, Bar };
    static Way WayOf(const HostBase& host, const char* setting);

    /// Keeps the sentence of an event, when it is one that the person wants to hear of.
    void Take(const HostBase& host, const HostEvent& event);
    struct Said {
        std::string text;
        /// Shorter, and only of the kinds that bring the bar.
        Phrase aloud;
        /// The bar comes to the screen for it.
        bool comes = false;
        int count = 0;
    };
    /// All of the last 10 seconds together, once. Without text while there is nothing to say.
    Said TakeDue();

private:
    Said m_waiting;
    double m_since = 0;
};

} // namespace next
