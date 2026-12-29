#include "platform/guard.h"

namespace next {

/// There is no guard on Linux yet, as there is no ceiling for the agents: Linux itself ends a program when there is no memory left.
struct Guard::State {};

std::unique_ptr<GuardSenses> SensesOfComputer() { return {}; }
std::unique_ptr<GuardSenses> SensesFromFile(const std::filesystem::path&) { return {}; }

Guard::Guard() = default;
Guard::~Guard() = default;

// The one of Windows keeps the function. NOLINTNEXTLINE(performance-unnecessary-value-param)
void Guard::Open(const std::string&, const GuardLimits&, std::unique_ptr<GuardSenses>, std::function<void(std::string_view)>) {}
void Guard::Update(const GuardLimits&) {}
void Guard::Close() {}
std::vector<GuardNotice> Guard::TakeNew() { return {}; }
std::vector<GuardNotice> Guard::Unread() const { return {}; }
void Guard::CloseNotices() {}
std::string Guard::TakeWord(unsigned long, const std::string&) { return ""; }

Guard& GetGuard() {
    static Guard guard;
    return guard;
}

} // namespace next
