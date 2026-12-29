#include "platform/watch.h"

namespace next {

/// Nothing on Linux writes the report of a window that does not answer yet. The desktop asks the person about such a window.
struct Watch::State {};

Watch::Watch() = default;
Watch::~Watch() = default;

void Watch::Open(Recorder&, void*) {}
void Watch::Beat() {}
std::optional<int> Watch::TakeStill() { return {}; }
void Watch::Close() {}

} // namespace next
