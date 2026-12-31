#include "platform/kept_process.h"

namespace next {

/// A keeper is a copy of nexthost, and there is no nexthost on Linux yet. Nobody gets a place for one here (keepers_linux.cpp), so
/// what a window starts ends with it. One that is asked for all the same did not start, and Problem says why.
// What the one of Windows keeps is only passed here. NOLINTBEGIN(performance-unnecessary-value-param)

namespace {

constexpr const char* kProblem = "Linux has no keeper yet, so a program cannot go on without its window";

} // namespace

struct KeptProcess::State {};

KeptProcess::KeptProcess() = default;
KeptProcess::~KeptProcess() = default;
KeptProcess::KeptProcess(KeptProcess&&) noexcept = default;
KeptProcess& KeptProcess::operator=(KeptProcess&&) noexcept = default;

void KeptProcess::Open(std::string, std::string, const KeeperPlace*) {}
bool KeptProcess::Start(const KeeperPlace&, const std::filesystem::path&, const std::vector<std::string>&, const std::filesystem::path&, const std::wstring&) { return false; }
bool KeptProcess::Attach(const std::string&, uint64_t) { return false; }
bool KeptProcess::WasAlone(const std::filesystem::path&, const std::string&) { return false; }

void KeptProcess::Send(const std::vector<std::string>&) {}
void KeptProcess::SendLine(const std::string&) {}
void KeptProcess::SendAllAndClose(const std::string&) {}
std::vector<std::string> KeptProcess::ReadLines() { return {}; }
bool KeptProcess::IsRunning() const { return false; }
unsigned long KeptProcess::ExitCode() const { return 1; }
unsigned long KeptProcess::Id() const { return 0; }
void KeptProcess::Kill() {}

void KeptProcess::Leave() {}
const std::string& KeptProcess::Keeper() const {
    static const std::string none;
    return none;
}
uint64_t KeptProcess::LastLine() const { return 0; }
uint64_t KeptProcess::LastBefore() const { return 0; }
void KeptProcess::Have(uint64_t) {}
bool KeptProcess::IsTaken() const { return false; }
bool KeptProcess::IsRefused() const { return false; }
bool KeptProcess::EndRefused(const std::string&) { return false; }
bool KeptProcess::TakesInput() const { return false; }
std::string KeptProcess::Problem() const { return kProblem; }

std::string KeptTerminal::Start(const KeeperPlace&, const std::filesystem::path&, const std::vector<std::string>&, const std::filesystem::path&, int, int, const std::wstring&) { return kProblem; }
bool KeptTerminal::Attach(const std::string&) { return false; }
bool KeptTerminal::Write(std::string_view) { return false; }
std::string KeptTerminal::Read() { return ""; }
bool KeptTerminal::HasAllBefore() const { return true; }
void KeptTerminal::Resize(int, int) {}
KeptTerminal::Size KeptTerminal::SizeBefore() const { return {}; }

// NOLINTEND(performance-unnecessary-value-param)

} // namespace next
