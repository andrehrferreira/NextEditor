#pragma once
#include <filesystem>
#include <string>

struct ImGuiViewport;

namespace next {

class App;
enum class BottomTab;
class Host;

// The parts of the workbench. Each one fills the window that is open now, and begins none of its own, except for the
// dialogs and the palette.

/// The tree of the folder, in the side bar.
void DrawExplorer(App& app);
/// Search in all the files of the folder, in the side bar.
void DrawSearch(App& app);
/// Files to commit, in the side bar.
void DrawChanges(App& app);

void DrawProblems(App& app);
void DrawOutput(App& app);
void DrawTerminal(App& app);
/// The window that the person works in: the main one, or one with tabs that left it. For what shows over it.
ImGuiViewport* FrontViewport();
/// If this panel of the block below is on the screen, in front of the others.
bool IsInFront(const App& app, BottomTab tab);

/// Asks what to do with unsaved work before it would be lost.
void DrawUnsaved(App& app);
/// Tells, after the editor opens again, what closed it and where the report is.
void DrawCrashNotice(App& app);
/// Tells which program of the agents was ended to keep the computer working, and why, until somebody closes it.
void DrawGuardNotice(App& app);
/// Search over files and commands, opened with Ctrl+P and Ctrl+Shift+P.
void DrawPalette(App& app);
/// The whole window: title bar, activity bar, side bar, documents, panel below, agent and status bar.
void DrawWorkbench(App& app);

} // namespace next
