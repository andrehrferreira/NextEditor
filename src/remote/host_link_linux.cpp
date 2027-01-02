#if !defined(_WIN32)

#include "remote/host_link.h"

namespace next {

struct HostLink::Shared {};

HostLink::HostLink() : m_shared(std::make_shared<Shared>()) {}
HostLink::~HostLink() = default;

void HostLink::Open(const std::filesystem::path&, const std::string&, Places) {}
void HostLink::Follow() {}
void HostLink::Update(App&) {}
void HostLink::Close() {}

HostLink::State HostLink::Now() const { return State::Off; }
std::string HostLink::Problem() const { return {}; }
void HostLink::StartAgain() {}
unsigned long HostLink::Process() const { return 0; }

void HostLink::Ask(std::string, Json, std::function<void(Json answer, std::string problem)> reply) {
    if (reply) reply(Json::object(), "nexthost is not enabled on Linux yet");
}

void HostLink::ShowBar() {}

} // namespace next

#endif
