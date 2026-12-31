#pragma once
#include "platform/json_text.h"
#include <string>
#include <string_view>

/// What the router of the person, 9router on this computer, says that it has.
namespace next::models {

/// The models of Grok and Kimi, the only ones of the router that a conversation uses: another name there could be an account of Claude.
bool IsOfRouter(std::string_view model);

/// From the list of the router, its answer to v1/models: [{"id": "xai/grok-4.7", "size": 500000, "isOffered": true}]. The size is the
/// room for the conversation in tokens, 0 when the list does not say. A model that takes no tools is left out.
Json RouterModels(const Json& list);

} // namespace next::models
