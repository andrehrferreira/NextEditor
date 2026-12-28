#include "git/ssh_vault.h"

namespace next {

/// On Linux the agent of the desktop keeps the passphrases, such as the one of GNOME, and ssh asks it by itself. So the vault
/// stays closed: nothing is given to the programs, nothing is asked and nothing stands on the screen.

SshVault::SshVault() = default;
SshVault::~SshVault() = default;

void SshVault::Open(App&) {}
void SshVault::Update(App&) {}
void SshVault::DrawQuestion(App&) {}
void SshVault::AskToUnlock() {}
void SshVault::Lock(App&) {}

bool SshVault::IsOpen() const { return false; }
bool SshVault::IsUnlocked() const { return false; }
int64_t SshVault::Expires() const { return 0; }
bool SshVault::IsAsking() const { return false; }
std::string SshVault::State() const { return "\"sshKept\":0,\"sshAsks\":false"; }

} // namespace next
