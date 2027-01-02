#include "nexthost/services/adapters.h"
#include <algorithm>

namespace next::services {

const std::vector<KindWords>& Kinds() {
    static const std::vector<KindWords> all = {
        {Kind::Image, "image", "Images", {"openai", "higgsfield", "router"}, "picture", "pictures", 20},
        {Kind::Model3d, "model-3d", "3D", {"own-script", "team-script", "meshy", "higgsfield", "tripo", "hitem3d"}, "3D model", "3D models", 5},
        {Kind::Speech, "speech", "Speech", {"elevenlabs"}, "recording", "recordings", 30},
        {Kind::Sound, "sound", "Sounds", {"elevenlabs"}, "sound", "sounds", 30},
        {Kind::Chat, "chat", "Opinion of another model", {"router", "openrouter", "kimi"}, "answer", "answers", 0, 20},
        {Kind::Judge, "judge", "Small decisions", {"jev"}, "decision", "decisions", 0, 200},
    };
    return all;
}

const KindWords& WordsOf(Kind kind) { return *std::ranges::find(Kinds(), kind, &KindWords::kind); }

const char* UnitOf(Kind kind) { return kind == Kind::Chat ? "tokens" : WordsOf(kind).many; }

ServiceList KnownServices() {
    return {
        OpenAi(),
        {.id = "higgsfield", .name = "Higgsfield", .kinds = {Kind::Image, Kind::Model3d}},
        LocalRouter(),
        {.id = "own-script", .name = "Our 3D", .kinds = {Kind::Model3d}, .ready = {Kind::Model3d}, .isOwn = true, .mostPictures = 4},
        {.id = "team-script", .name = "Our 3D of the team", .kinds = {Kind::Model3d}, .ready = {Kind::Model3d}, .isOwn = true, .isOfTeam = true, .mostPictures = 4},
        Meshy(),
        Tripo(),
        {.id = "hitem3d", .name = "Hitem3D", .kinds = {Kind::Model3d}},
        ElevenLabs(),
        OpenRouter(),
        Kimi(),
        Jev(),
    };
}

const Service* Find(const ServiceList& services, std::string_view id) {
    const auto found = std::ranges::find_if(services, [&](const Service& each) { return id == each.id; });
    return found == services.end() ? nullptr : &*found;
}

bool Service::Can(Kind kind) const { return (begin || isOwn) && std::ranges::contains(ready, kind); }

bool Service::WantsKey(Kind kind) const { return !isKeyOptional || std::ranges::contains(withKey, kind); }

bool Service::IsOfPlan(Kind kind) const { return std::ranges::contains(ofPlan, kind); }

} // namespace next::services
