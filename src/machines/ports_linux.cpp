#if !defined(_WIN32)

#include "machines/ports.h"

namespace next {

struct ContainerPorts::State {};

void ContainerPorts::Start(const PortPlaces&, const PortRules&) {}
unsigned long long ContainerPorts::Changes() const { return 0; }
bool ContainerPorts::IsReady() const { return false; }
bool ContainerPorts::IsOver() const { return true; }
std::string ContainerPorts::Problem() const { return "Container port forwarding is not enabled on Linux yet"; }
std::vector<ContainerPort> ContainerPorts::List() const { return {}; }
std::vector<unsigned short> ContainerPorts::TakeNews() { return {}; }
void ContainerPorts::Open(unsigned short, unsigned short) {}
void ContainerPorts::Close(unsigned short) {}
void ContainerPorts::EndRun(const std::string&) {}
ContainerPorts::RunEnd ContainerPorts::EndOf(const std::string&) const { return RunEnd::Left; }
void ContainerPorts::End() {}

} // namespace next

#endif
