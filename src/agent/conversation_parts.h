#pragma once

#include "agent/conversation.h"
#include "remote/keepers.h"

namespace next {

/// Seconds that a request may still take when its account reached the ceiling of the person, and between two looks if that still holds.
constexpr double kRequestEndsWithin = 60, kLooksAtCeiling = 5;
/// Name of what Claude Code asks the editor before each tool that reads or changes a file.
constexpr const char* kBeforeFile = "before-file";
/// The same after each command, and the seconds that Claude Code waits for a window that stands still.
constexpr const char* kAfterCommand = "after-command";
constexpr const char* kBeforeCommand = "before-command";
constexpr const char* kStop = "The user doesn't want to proceed with this tool use. The tool use was rejected. Stop what you are doing and wait for the user to tell you how to proceed.";

/// Seconds without a word of a conversation before the editor judges if it may rest.
constexpr int64_t kSettles = 3;

/// The window that saved this of a kept process is another one, and it is still there.
inline bool IsInAnotherWindow(const Json& kept) { return IsWithAnother(static_cast<unsigned long>(NumberOf(kept, "window")), TextOf(kept, "born"), TextOf(kept, "id")); }

inline Json TextBlock(const std::string& text) { return {{"type", "text"}, {"text", text}}; }

/// A message of the person as Claude Code takes it. In conversation_send.cpp.
Json ContentOf(const Draft& draft);

} // namespace next
