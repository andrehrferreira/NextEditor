#pragma once
#include "platform/json_text.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

/// The conversations that Claude Code keeps, one file for each. The editor only reads them, and gives the files of the agents to the
/// conversation that goes on from another.
namespace next {

/// A conversation of before, as the list shows it.
struct PastConversation {
    std::string session;
    std::filesystem::path file;
    std::string title;
    /// Of the last message, in seconds since 1970.
    int64_t time = 0;
    uintmax_t size = 0;
    /// Id of the account that has the file.
    std::string account;
};

/// An account by its id, and its folder.
using AccountFolders = std::vector<std::pair<std::string, std::filesystem::path>>;

/// The conversations that were had in a folder, with any of the accounts, the newest first. It reads only the two ends of
/// each file, and takes a moment with many of them, so call it on another thread.
std::vector<PastConversation> ListConversations(const AccountFolders& accounts, const std::filesystem::path& folder);
/// File of a conversation, empty when this account does not have it.
std::filesystem::path FindConversation(const std::filesystem::path& account, const std::string& session);

/// The file of an agent of the conversation with this file. Claude Code looks for it only there.
std::filesystem::path FileOfAgent(const std::filesystem::path& conversation, const std::string& agent);
/// Where the conversation of this file goes on with an account and as another session.
std::filesystem::path NextFile(const std::filesystem::path& file, const std::filesystem::path& account, const std::string& session);
/// Gives the agents of a conversation to the one that goes on from it. They are the same files under a second name, because they can
/// be a gigabyte, and copies when the account is on another disk. Nothing that is there already is changed.
void BringAgents(const std::filesystem::path& from, const std::filesystem::path& to);

struct ReadConversation {
    /// The messages that count, in order: what was cut away or tried in another way is not here.
    std::vector<Json> messages;
    std::string title;
    /// Somebody gave it that title. Otherwise it is only the start of the first message.
    bool hasName = false;
    /// There is more before the first message.
    bool isCut = false;
    std::string problem;
};
/// The folder of a conversation has the whole path of its project in its name, so the file can pass the 260 letters of
/// Windows. What starts like this has no such end.
std::filesystem::path LongPath(const std::filesystem::path& path);
/// The name that Claude Code gives to the folder of the conversations of a folder.
std::string ProjectName(const std::filesystem::path& folder);
/// Reads the end of a file up to this many bytes, 0 for all of it. For another thread too.
ReadConversation ReadTranscript(const std::filesystem::path& file, uintmax_t largest);
/// A few words from the start of a message, for a conversation that has no title yet.
std::string ShortTitle(std::string_view text);

} // namespace next
