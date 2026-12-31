#pragma once
#include "platform/json_text.h"
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace next {

/// Tokens that the model read and wrote.
struct TokenUse {
    /// Read for the first time, which costs the whole price: new input, and what was written to the cache.
    int64_t input = 0;
    int64_t output = 0;
    /// Read again from the cache, for about a tenth of the price. Each request reads the whole conversation again.
    int64_t cache = 0;
    TokenUse operator+(const TokenUse& other) const { return {input + other.input, output + other.output, cache + other.cache}; }
};

/// The tokens of one conversation. Claude Code tells the use of a message with each of its parts, and at first with an
/// output that is not whole, so each message counts once, with the most that was told of it.
class TokenCount {
public:
    void Take(const std::string& message, const Json& usage);
    const TokenUse& Total() const { return m_total; }
    /// All that the model read for the newest message, which is how long the conversation is.
    int64_t Context() const { return m_context; }
    /// It was summed up, and how long it is now is known only with the next message.
    void ForgetContext() { m_context = 0; }

private:
    std::map<std::string, TokenUse> m_messages;
    TokenUse m_total;
    int64_t m_context = 0;
};

/// Reads what the agents that work add to their own files. The stream has the input of their messages, and only the start
/// of the output: the whole output of each message is only there.
class AgentFiles {
public:
    /// An agent that works: its task, and the use of the tool that started it.
    struct Work {
        std::string task;
        std::string tool;
    };
    /// Looks about twice a second. `folder` is the one of the conversation. Calls `take` with the tool and each message.
    template <typename Take>
    void Update(const std::filesystem::path& folder, const std::vector<Work>& agents, Take take) {
        for (const auto& [tool, message] : Read(folder, agents)) take(tool, message);
    }

private:
    using Clock = std::chrono::steady_clock;
    struct Followed {
        std::string tool;
        uintmax_t from = 0;
        uintmax_t part = 0;
        /// The last message is written a moment after the agent ends.
        Clock::time_point until;
    };
    std::vector<std::pair<std::string, Json>> Read(const std::filesystem::path& folder, const std::vector<Work>& agents);

    std::map<std::string, Followed> m_followed;
    Clock::time_point m_next;
};

/// "950", "12k" or "1.4M".
std::string ShortCount(int64_t count);
/// "12,345".
std::string WholeCount(int64_t count);

} // namespace next
