#pragma once
#include <filesystem>
#include <string>

/// The address on this computer where a conversation with a model of another company gets its answers. Claude Code speaks to it with a
/// token that is good only here, and the key of the person is put in on the way out. See docs/specs/ai-services.md.
///
/// It is a mode of nexthost.exe, one process for each window that has such a conversation, and none of the rest of the host runs for it.
/// The window and the address speak by lines of JSON.
///
///     to it     {"do": "open", "id": "1", "token": "...", "model": "minimax/minimax-m3"}   a conversation, and the only model that it may use.
///                                                                                          With "service": "router" the router of the person answers it
///               {"do": "close", "id": "1"}
///               {"do": "key", "sealed": "..."}                                             the key of the person, and without one it is forgotten. Also with "service"
///               {"do": "look"}                                                             what the router has. It is asked at most once a minute
///     from it   {"is": "ready", "port": 50000, "hasKey": true, "hasRouterKey": false, "looks": true}   "looks" when a "router" comes by itself
///               {"is": "router", "isThere": true, "models": [...]}                         after each look, with the models of router_list.h
///               {"is": "key", "service": "openrouter", "hasKey": true, "problem": ""}      after each "key", and when the file changes
///               {"is": "answer", "id": "1", "status": 200, "cost": 0.01, "problem": ""}    the end of a request. Never what was said in it
namespace next::models {

struct AddressOptions {
    /// The file of the keys, which is the one of the AI services.
    std::filesystem::path keys;
    /// The service: "https://openrouter.ai/api/", or the one of a check on this computer.
    std::string service;
    /// The router of the person on this computer, or the one of a check. Empty for none.
    std::string router;
    /// The port that it had before it fell, so that the conversations find it again. 0 for any.
    unsigned short port = 0;
};

inline constexpr const char* kOpenRouter = "https://openrouter.ai/api/";
/// By its number, because Windows takes seconds to find out that nobody is at "localhost".
inline constexpr const char* kRouter = "http://127.0.0.1:20128/";

/// Runs until the window closes the line. Returns the exit code of the process.
int RunAddress(const AddressOptions& options);

} // namespace next::models
