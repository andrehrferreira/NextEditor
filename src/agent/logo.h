#pragma once
#include <imgui.h>
#include <string_view>

namespace next {

class Conversation;

/// The sign of the one that made an AI, of the font of the icons.
struct Logo {
    const char* sign;
    ImU32 tint;
};

/// Of a maker as ProviderSpec names it. One without a sign has the robot.
Logo LogoOf(std::string_view provider);
/// Of the AI that answers in a conversation: with Claude Code that can be the model of another maker.
Logo LogoOf(const Conversation& conversation);

} // namespace next
