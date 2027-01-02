#if !defined(_WIN32)

#include "update/release.h"

namespace next {

void Releases::Open(const std::filesystem::path& store) {
    m_store = store;
    m_whyOff = "Automatic releases are not available on Linux yet";
}

void Releases::Update(App& /*app*/, double /*now*/) {}
void Releases::Look(App& /*app*/) {}
void Releases::Upgrade(App& /*app*/) {}
const Release* Releases::Found() const { return nullptr; }
float Releases::Progress() const { return 0.0f; }

} // namespace next

#endif
