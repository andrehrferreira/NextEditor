#pragma once
#include "agent/timeline.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// What Rulebook keeps about a conversation, in .rulebook/sessions of its folder or of one above it.
struct Journal {
    /// The list of its requests. Empty when it has no journal.
    std::filesystem::path file;
    /// Something was asked, and nothing of it is open.
    bool isDone = false;
};

/// The journal of the first of these sessions that has one.
Journal JournalOf(const std::filesystem::path& folder, const std::vector<std::string>& sessions);

/// When something was said or done there, in seconds since 1970, without what the editor itself added. 0 for never.
int64_t LastWordAt(const Timeline& timeline);

/// The first message of a new conversation that goes on from this one. With a journal it only names the places. Without one it
/// has the words of the person, the open steps, the files and the last answer, under 4,000 letters.
std::string AfreshText(const Timeline& timeline, const std::filesystem::path& folder, const std::filesystem::path& journal, const std::filesystem::path& record);

} // namespace next
