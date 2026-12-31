#pragma once
#include "platform/json_text.h"
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// What an agent wants to do, in its own words.
struct AskedUse {
    std::string tool;
    /// Of the protocol, such as "edit" or "execute". Empty when the agent does not tell it.
    std::string kind;
    Json input;
    /// Files that the agent names beside the input.
    std::vector<std::string> paths;
};

/// If the editor may say yes in "acceptEdits" or "auto", for an agent that has no such mode of its own. What it does not understand is
/// for the person. The rules are in docs/specs/own-agents.md.
bool IsSafeUse(const std::filesystem::path& folder, const std::string& mode, const AskedUse& use);

} // namespace next
