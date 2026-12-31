#include "app/app.h"
#include "update/release.h"

namespace next {

/// There is no release for Linux yet: a new build comes with scripts/install_linux.sh.

void Releases::Open(const std::filesystem::path& store) {
    m_store = store;
    m_whyOff = "There is no release for Linux yet. git pull and scripts/install_linux.sh bring a new version";
}

void Releases::Update(App&, double) {}
void Releases::Look(App& app) { app.Notify(LogLevel::Info, "Update", m_whyOff); }
void Releases::Upgrade(App&) {}
const Release* Releases::Found() const { return nullptr; }
float Releases::Progress() const { return 0; }

} // namespace next
