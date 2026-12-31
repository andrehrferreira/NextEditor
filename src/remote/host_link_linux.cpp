#include "remote/host_link.h"
#include "platform/places.h"

namespace next {

/// There is no nexthost on Linux yet. A window has none, as when the person does not want one, so nothing shows a problem.
// What the one of Windows keeps is only passed here. NOLINTBEGIN(performance-unnecessary-value-param)

HostLink::HostLink() = default;
HostLink::~HostLink() = default;

void HostLink::Open(const std::filesystem::path&, const std::string&, Places) {
    SetVariable("NEXTHOST", "none"); // the scripts and agents of this window look for none
}

void HostLink::Follow() {}
void HostLink::Update(App&) {}
void HostLink::Close() {}
HostLink::State HostLink::Now() const { return State::Off; }
std::string HostLink::Problem() const { return ""; }
void HostLink::StartAgain() {}
unsigned long HostLink::Process() const { return 0; }
void HostLink::ShowBar() {}

void HostLink::Ask(std::string, Json, std::function<void(Json answer, std::string problem)> reply) { reply(nullptr, "The host is not running"); }

// NOLINTEND(performance-unnecessary-value-param)

} // namespace next
