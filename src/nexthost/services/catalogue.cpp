#include "nexthost/services/adapters.h"
#include <algorithm>

namespace next::services {

const std::vector<KindWords>& Kinds() {
    static const std::vector<KindWords> all = {
        {Kind::Image, "image", "Images", {"openai", "higgsfield", "router"}},
        {Kind::Model3d, "model-3d", "3D", {"meshy", "higgsfield", "tripo", "hitem3d"}},
        {Kind::Speech, "speech", "Speech", {"elevenlabs"}},
        {Kind::Sound, "sound", "Sounds", {"elevenlabs"}},
        {Kind::Chat, "chat", "Opinion of another model", {"router", "openrouter", "kimi"}},
        {Kind::Judge, "judge", "Small decisions", {"jev"}},
    };
    return all;
}

const KindWords& WordsOf(Kind kind) { return *std::ranges::find(Kinds(), kind, &KindWords::kind); }

std::vector<Service> KnownServices() {
    return {
        {.id = "openai", .name = "GPT", .kinds = {Kind::Image}},
        {.id = "higgsfield", .name = "Higgsfield", .kinds = {Kind::Image, Kind::Model3d}},
        LocalRouter(),
        {.id = "meshy", .name = "Meshy", .kinds = {Kind::Model3d}},
        {.id = "tripo", .name = "Tripo", .kinds = {Kind::Model3d}},
        {.id = "hitem3d", .name = "Hitem3D", .kinds = {Kind::Model3d}},
        {.id = "elevenlabs", .name = "ElevenLabs", .kinds = {Kind::Speech, Kind::Sound}},
        {.id = "openrouter", .name = "OpenRouter", .kinds = {Kind::Chat}, .addresses = {"https://openrouter.ai/api/"}},
        {.id = "kimi", .name = "Kimi", .kinds = {Kind::Chat}},
        {.id = "jev", .name = "Jev", .kinds = {Kind::Judge}},
    };
}

const Service* Find(const std::vector<Service>& services, std::string_view id) {
    const auto found = std::ranges::find_if(services, [&](const Service& each) { return id == each.id; });
    return found == services.end() ? nullptr : &*found;
}

bool Service::Can(Kind kind) const { return begin && std::ranges::contains(ready, kind); }

} // namespace next::services
