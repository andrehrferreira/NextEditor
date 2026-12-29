#pragma once
#include "mods/python_object.h"
#include "remote/operations.h"
#include <filesystem>
#include <imgui.h>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace next {

/// A function that a mod gave to the editor. After an error it rests until the mod is read again.
struct ModFunctionOf {
    /// Id of a command, title of a panel or name of an event.
    std::string name;
    std::string title;
    PyRef run;
    bool isStopped = false;
    /// For a panel: it asked for a window of its own.
    bool isFloating = false;
    /// For a command: it has a button on the board.
    bool isOnBoard = false;
};

/// An operation that takes several frames.
struct ModRequest {
    const RemoteOperation* operation = nullptr;
    RemoteCall call;
    double since = 0;
    /// Gets the answer, null when nobody waits for it.
    PyRef then;
};

/// All that one version of a mod added to the editor. Without it, nothing of the mod is left.
struct ModVersion {
    std::vector<ModFunctionOf> commands;
    std::vector<ModFunctionOf> panels;
    std::vector<ModFunctionOf> listeners;
    std::vector<ModRequest> requests;
    std::map<std::string, ImU32> colors;
    /// Pictures that it drew, which are read again with the mod.
    std::set<std::filesystem::path> pictures;
    PyRef memory;
    /// Tells the controls with the same label apart, in the panel that is being drawn.
    std::map<std::string, int> labels;
};

/// A color of the theme or one that a mod wrote: "blue", "#89b9ef", "#89b9ef80" or (137, 185, 239).
ImU32 ToColor(PyObject* object);
/// The colors changed by a mod have to reach the theme.
void NoteColorChange();
bool TakeColorChange();

} // namespace next
