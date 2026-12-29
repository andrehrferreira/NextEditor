#pragma once
#include <string>

namespace next {

class App;
class Assistant;
class Conversation;

/// The part of a menu with the models of OpenRouter, for the active conversation. `typed` is the name that the person types there.
void DrawOtherModels(App& app, Assistant& assistant, std::string& typed);
/// "OpenRouter · MiniMax M3 · $0.0123", for a conversation with one of them.
std::string OtherModelText(const Conversation& tab);
/// The same with what the person has to know about it.
std::string OtherModelTip(const Assistant& assistant, const Conversation& tab);

} // namespace next
