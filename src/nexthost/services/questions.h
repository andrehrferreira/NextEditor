#pragma once
#include "nexthost/services/service.h"
#include "platform/json_text.h"
#include <string>

/// What the adapters of the chat services share: how a question goes out, and what of an answer the session gets.
namespace next::services {

/// The most tokens that a model writes, with those that it thinks in. It is the limit of what an answer costs.
inline constexpr int kMostWritten = 16000;
/// The same for one question: who asked may want less, never more.
int MostWritten(const Work& work);

/// The question with its files, as the messages of a chat.
Json MessagesOf(const Work& work);
/// The text of an answer that came with the status 200.
Outcome ReadMessage(const Json& answer);
/// Nearly how many tokens go out. Nobody but the service counts them exactly.
size_t TokensOf(const Work& work);
/// The most that `count` of it take: things, tokens or decisions.
double MostOf(const Work& work, size_t count);
/// "about 1200 tokens go out and at most 16000 come back".
std::string TokenWords(const Work& work);

} // namespace next::services
