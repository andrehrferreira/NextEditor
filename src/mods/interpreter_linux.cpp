#include "mods/interpreter.h"
#include "mods/mod_module.h"

namespace next {

/// Mods run Python inside of the editor, and the editor brings that Python only for Windows. Here it never starts, so a mod
/// that is turned on says why, and whoever has none hears nothing of it.
std::string StartPython(const std::filesystem::path&, const std::filesystem::path&) { return "Mods run only on Windows for now"; }
bool HasPython() { return false; }

// Nothing below is called while there is no Python.
PythonTurn::PythonTurn() = default;
PythonTurn::~PythonTurn() = default;
Outcome CallWatched(PyObject*, const PyRef&, double) { return {}; }
PyRef HostFunction(const char*) { return {}; }
void InterruptHarder() {}

} // namespace next
