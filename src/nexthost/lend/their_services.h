#pragma once
#include "nexthost/services/service.h"
#include "platform/json_text.h"
#include <map>
#include <string>
#include <string_view>

namespace next::lend {

/// The service and the kind of work in a name such as "openai:image". Without `words` when this version does not know it.
struct ServiceKind {
    std::string service;
    const services::KindWords* words = nullptr;
};
ServiceKind ServiceKindOf(const Json& kind);

/// The services with a key that the other PCs lend to the person of this one, as each of them said it on this connection. Only in memory:
/// a PC says it again as soon as it is connected. See docs/specs/team-network.md, "AI services of others".
class TheirServices {
public:
    /// The `things` of a PC. They can be anything: when one of them is not as it should be, what the PC said before stays. Those of a
    /// kind that this version does not know are passed over.
    void Take(const std::string& pc, const Json& things);
    bool Has(const std::string& pc) const { return m_things.contains(pc); }
    void Erase(const std::string& pc) { m_things.erase(pc); }
    void Clear() { m_things.clear(); }
    /// For the page, of all PCs: each thing with `id`, the PC that lends it. What is known of that PC itself is added by who knows it.
    Json All() const;

private:
    std::map<std::string, Json> m_things;
};

} // namespace next::lend
