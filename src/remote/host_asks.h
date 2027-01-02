#pragma once
#include "remote/operations.h"
#include <cstddef>
#include <string>

/// Shared by the operations that only the host of the editor may ask a window for.
namespace next {

struct Question;

/// Throws when somebody else than the host asks.
void CheckHost(const App& app, const RemoteCall& call);
/// The conversation of a session, or the active one without a name of a session. Throws when it is not open, or not the host asks.
Conversation& Asked(App& app, const RemoteCall& call);
/// The open question of a conversation, with at most this many bytes of what it is about.
Json DescribeQuestion(const App& app, const Conversation& tab, size_t longest);
/// The first bytes of a text, without half of a letter at the end.
std::string Start(std::string text, size_t most);

} // namespace next
