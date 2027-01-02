#if !defined(_WIN32)

#include "mods/mod_module.h"

namespace next {

ModRuns::ModRuns(ModContext context) : m_context(context), m_before(nullptr) {}
ModRuns::~ModRuns() = default;

ModContext& RunningMod() { throw std::runtime_error("Python mods are not enabled on Linux yet"); }
bool IsThreadOfWindow() { return true; }
void MakeEditorModule() {}
void InterruptHarder() {}

} // namespace next

#endif
