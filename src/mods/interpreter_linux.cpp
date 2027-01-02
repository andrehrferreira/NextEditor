#if !defined(_WIN32)

#include "mods/interpreter.h"
#include "mods/mod_module.h"
#include "mods/python_api.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include <array>
#include <chrono>
#include <clocale>
#include <csignal>
#include <dlfcn.h>
#include <format>
#include <mutex>
#include <thread>
#include <type_traits>

namespace next {
namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kWatchEvery = std::chrono::milliseconds(50);
constexpr auto kAgain = std::chrono::milliseconds(300);

struct Watch {
    std::mutex mutex;
    bool isRunning = false;
    Clock::time_point end;
    int interrupts = 0;
};

PyThreadState* g_window = nullptr;
int g_turns = 0;
int g_calls = 0;
Watch* g_watch = nullptr;
PyObject* g_host = nullptr;
PyObject* g_tookTooLong = nullptr;

std::string LoadPython(const std::filesystem::path& runtime) {
    void* library = nullptr;
    constexpr std::array<const char*, 5> kCandidates = {
        "libpython3.13.so.1.0",
        "libpython3.13.so.1",
        "libpython3.14.so.1.0",
        "libpython3.14.so.1",
        "libpython3.so",
    };

    if (!runtime.empty()) {
        for (const char* name : kCandidates) {
            const std::filesystem::path full = runtime / name;
            library = ::dlopen(full.c_str(), RTLD_NOW | RTLD_GLOBAL);
            if (library) break;
        }
    }
    if (!library) {
        for (const char* name : kCandidates) {
            library = ::dlopen(name, RTLD_NOW | RTLD_GLOBAL);
            if (library) break;
        }
    }
    if (!library) {
        const char* err = ::dlerror();
        return std::format("Python 3.13/3.14 shared library could not be loaded: {}", err ? err : "not found");
    }

    std::string missing;
    const auto find = [&](auto& pointer, const char* name) {
        pointer = reinterpret_cast<std::remove_reference_t<decltype(pointer)>>(::dlsym(library, name));
        if (!pointer && std::string_view(name) != "_PyOS_SigintEvent") {
            missing += std::string(" ") + name;
        }
    };
#define NEXT_FIND(result, name, parameters) find(name, #name);
    NEXT_PYTHON_FUNCTIONS(NEXT_FIND)
#undef NEXT_FIND
#define NEXT_FIND(name) find(name, #name);
    NEXT_PYTHON_FLAGS(NEXT_FIND)
#undef NEXT_FIND
    return missing.empty() ? "" : "This is another version of Python, without" + missing;
}

void WatchCalls() {
    for (;;) {
        std::this_thread::sleep_for(kWatchEvery);
        const std::scoped_lock lock(g_watch->mutex);
        if (!g_watch->isRunning || Clock::now() < g_watch->end) continue;
        if (!g_watch->interrupts++) WriteLog("warning", "Mods", "A mod does not come back, so it is interrupted");
        g_watch->end = Clock::now() + kAgain;
        PyErr_SetInterruptEx(SIGINT);
    }
}

int RaiseInEachLine(PyObject*, void*, int, PyObject*) {
    PyErr_SetNone(g_tookTooLong);
    return -1;
}

void BeginWatch(double seconds) {
    const std::scoped_lock lock(g_watch->mutex);
    g_watch->isRunning = true;
    g_watch->interrupts = 0;
    g_watch->end = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
}

void EndWatch() {
    {
        const std::scoped_lock lock(g_watch->mutex);
        g_watch->isRunning = false;
        if (!g_watch->interrupts) return;
    }
    PyEval_SetTrace(nullptr, nullptr);
    if (PyErr_CheckSignals()) PyErr_Clear();
}

} // namespace

void InterruptHarder() {
    bool isAgain = false;
    {
        const std::scoped_lock lock(g_watch->mutex);
        isAgain = g_watch->interrupts > 1;
    }
    if (isAgain) PyEval_SetTrace(RaiseInEachLine, nullptr);
}

std::string StartPython(const std::filesystem::path& runtime, const std::filesystem::path& library) {
    if (const std::string problem = LoadPython(runtime); !problem.empty()) return problem;
    *Py_IsolatedFlag = *Py_IgnoreEnvironmentFlag = *Py_NoSiteFlag = *Py_NoUserSiteDirectory = *Py_DontWriteBytecodeFlag = *Py_UTF8Mode = 1;
    static const std::wstring program = L"python3";
    Py_SetProgramName(program.c_str());
    const std::string locale = std::setlocale(LC_CTYPE, nullptr);
    Py_InitializeEx(0);
    std::setlocale(LC_CTYPE, locale.c_str());
    g_turns = 1;
    std::string problem;
    try {
        MakeEditorModule();
        if (PyList_Append(PySys_GetObject("path"), FromText(PathText(library)).Get())) throw PythonError();
        g_host = PyRef::Take(PyImport_ImportModule("editor._host")).Release();
        if (!g_host) throw PythonError();
        g_tookTooLong = PyRef::Take(PyObject_GetAttrString(g_host, "TookTooLong")).Release();
        g_watch = new Watch;
        std::thread(WatchCalls).detach();
    } catch (const PythonError&) {
        const PyRef error = PyRef::Take(PyErr_GetRaisedException());
        problem = "The module editor did not load: " + ToText(PyRef::Take(PyObject_Str(error.Get())).Get());
    }
    g_turns = 0;
    g_window = PyEval_SaveThread();
    return problem;
}

bool HasPython() { return g_watch != nullptr; }
PyRef HostFunction(const char* name) { return PyRef::Take(PyObject_GetAttrString(g_host, name)); }

PythonTurn::PythonTurn() {
    if (!g_turns++) PyEval_RestoreThread(g_window);
}

PythonTurn::~PythonTurn() {
    if (!--g_turns) g_window = PyEval_SaveThread();
}

Outcome CallWatched(PyObject* function, const PyRef& arguments, double seconds) {
    if (!g_calls++) BeginWatch(seconds);
    Outcome outcome;
    if (PyObject* result = PyObject_CallObject(function, arguments.Get())) outcome.result = PyRef::Take(result);
    else outcome.error = PyRef::Take(PyErr_GetRaisedException());
    if (!--g_calls) EndWatch();
    outcome.tookTooLong = outcome.error && PyRef::Take(PyObject_Type(outcome.error.Get())).Get() == g_tookTooLong;
    return outcome;
}

} // namespace next

#endif
