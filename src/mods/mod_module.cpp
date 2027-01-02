#include "mods/mod_module.h"
#include "mods/python_api.h"
#include <algorithm>
#include <iterator>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

ModContext* g_running = nullptr;
std::thread::id g_windowThread{};
PyObject* g_error = nullptr;

const std::vector<ModFunction>& Functions() {
    static const std::vector<ModFunction> functions = [] {
        std::vector<ModFunction> all = ModEditorFunctions();
        std::ranges::copy(ModDrawFunctions(), std::back_inserter(all));
        return all;
    }();
    return functions;
}

/// Every call from Python comes through here. `self` is the number of the function. No exception of C++ goes on into Python.
PyObject* Enter(PyObject* self, PyObject* arguments) noexcept {
    try {
        return Functions()[static_cast<size_t>(PyLong_AsLongLong(self))].run(ModArguments(arguments)).Release();
    } catch (const PythonError&) {
        return nullptr;
    } catch (const std::exception& problem) {
        PyErr_SetString(g_error, problem.what());
        return nullptr;
    }
}

} // namespace

ModRuns::ModRuns(ModContext context) : m_context(context), m_before(std::exchange(g_running, &m_context)) {}
ModRuns::~ModRuns() { g_running = m_before; }

bool IsThreadOfWindow() { return std::this_thread::get_id() == g_windowThread; }

ModContext& RunningMod() {
    if (!IsThreadOfWindow()) throw std::runtime_error("Only the thread of the window can use the editor. Keep what a thread finds in a variable, and use it in the event \"frame\"");
    if (!g_running) throw std::runtime_error("No mod is running");
    return *g_running;
}

void MakeEditorModule() {
    g_windowThread = std::this_thread::get_id();
    const PyRef module = PyRef::Take(PyImport_AddModuleRef("_editor"));
    g_error = PyRef::Take(PyErr_NewException("editor.Error", nullptr, nullptr)).Release();
    PyObject_SetAttrString(module.Get(), "Error", g_error);
    static std::vector<PyMethodDef> definitions; // Python keeps pointers to them
    for (const ModFunction& function : Functions()) definitions.push_back({function.name, Enter, METH_VARARGS, nullptr});
    for (size_t i = 0; i < definitions.size(); ++i) {
        const PyRef function = PyRef::Take(PyCFunction_NewEx(&definitions[i], FromInteger(static_cast<long long>(i)).Get(), nullptr));
        PyObject_SetAttrString(module.Get(), definitions[i].ml_name, function.Get());
    }
}

} // namespace next
