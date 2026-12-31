#pragma once
#include "nexthost/services/service.h"

/// Every adapter, each in a file of its own. What it was written after is at the top of that file and in docs/specs/ai-services.md.
namespace next::services {

/// The router that a person may have on this computer, with the logins of several plans behind one address (9router).
Service LocalRouter();
Service OpenAi();
Service ElevenLabs();
Service Meshy();
Service Tripo();
Service OpenRouter();
Service Kimi();
Service Jev();

} // namespace next::services
