#if !defined(_WIN32)

#include "pulls/notice.h"

namespace next {

struct Notice::State {};

Notice::Notice() = default;
Notice::~Notice() = default;

void Notice::Show(const std::string& /*title*/, const std::string& /*text*/) {}
bool Notice::WasPressed() { return false; }

} // namespace next

#endif
