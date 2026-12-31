#pragma once
#include "platform/json_text.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace next {

/// Saves tokens of the agents without a change of their work, by what the editor answers before and after their tools.
/// The cache of an agent ends after 5 minutes without a request, and then all of its context is paid again.
class Thrift {
public:
    /// Before a command of an agent. One that may take longer than `agent.longest-wait` gets that limit: Claude Code then
    /// lets it go on in the background and the agent goes on too. Null when the command stays as it is.
    Json BeforeCommand(const std::string& agent, const Json& input) const;
    /// What to tell an agent whose context is over `agent.hand-over-at`, once, and again when it grew by a third of that. Usually empty.
    std::string TakeWord(const std::string& agent, int64_t context);

private:
    /// The context of each agent when it was told.
    std::map<std::string, int64_t> m_told;
};

/// The context from which an agent has to hand over, in tokens. 0 is never.
int64_t HandOverAt();
/// The window that Claude Code counts with when it sums a conversation up, in tokens. 0 leaves it to Claude Code. Never more than
/// the room of the model, when Claude Code does not know that by itself.
int64_t CompactAt(int64_t room = 0);

/// Where the table of models writes what it chose for each agent, without a word of the task. Empty when the settings have no folder.
std::filesystem::path ModelCounts();
/// What python/nexteditor_model.py is given: count or on, that file, and the lines of the table. Empty when the table is off.
std::vector<std::string> ModelTable();

} // namespace next
