#pragma once
#include "mods/python_object.h"
#include <stdexcept>
#include <vector>

namespace next {

class App;
struct Mod;
struct ModVersion;

/// What a mod can do now. Drawing works only inside of a panel or in the event "frame".
enum class ModPlace { Nowhere, Panel, Frame };

/// The mod that runs now, for the functions that it calls.
struct ModContext {
    App& app;
    Mod& mod;
    /// Where the things go that it adds.
    ModVersion& version;
    ModPlace place = ModPlace::Nowhere;
};

/// While it lives, what Python asks for comes from this mod.
class ModRuns {
public:
    explicit ModRuns(ModContext context);
    ~ModRuns();
    ModRuns(const ModRuns&) = delete;
    ModRuns& operator=(const ModRuns&) = delete;

private:
    ModContext m_context;
    [[maybe_unused]] ModContext* m_before;
};

/// The mod that runs now. Throws when a thread of a mod asks, because only the thread of the window can use the editor.
ModContext& RunningMod();
/// False for a thread that a mod started.
bool IsThreadOfWindow();

/// What a function of the module got.
class ModArguments {
public:
    explicit ModArguments(PyObject* tuple) : m_items(ToItems(tuple)) {}
    PyObject* operator[](size_t index) const {
        if (index >= m_items.size()) throw std::runtime_error("A value is missing");
        return m_items[index].Get();
    }
    std::string Text(size_t index) const { return ToText((*this)[index]); }
    float Number(size_t index) const { return static_cast<float>(ToNumber((*this)[index])); }
    bool Bool(size_t index) const { return ToBool((*this)[index]); }

private:
    std::vector<PyRef> m_items;
};

/// One function that the files in python/mods/editor call. What it throws becomes an editor.Error.
struct ModFunction {
    const char* name;
    PyRef (*run)(const ModArguments&);
};
/// Makes the module _editor, with the functions of the editor and those of ui.
void MakeEditorModule();
std::vector<ModFunction> ModEditorFunctions();
std::vector<ModFunction> ModDrawFunctions();

/// Writes to the log what the threads of the mods printed.
void WriteThreadMessages(App& app);
/// Raises in the mod that did not stop after the first interrupt, wherever it is.
void InterruptHarder();

} // namespace next
