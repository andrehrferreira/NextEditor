#pragma once
#include "platform/json_text.h"
#include <string>
#include <string_view>

namespace next {

class App;

// The panel Terminal: shells where the person types, one or more, and what the scripts of the editor print.

/// Takes what the shells and the script wrote. To call in every frame, also while the panel is closed: a program whose text
/// nobody takes stops until somebody does.
void ReadTerminals(App& app);
/// The keys go to a shell, so only the commands that VS Code also keeps for itself run from the keyboard.
bool TerminalHasKeys();
/// If a command of the editor runs with these keys while the person types in a shell.
bool PassesTerminal(std::string_view command, int keys);
/// Opens one more shell in the panel, and gives it the keys.
void NewTerminal(App& app);
/// Opens one more beside the one in front, with the same program.
void SplitTerminal(App& app);
/// The shells that this computer has, as entries of the menu that is open now. A click opens a terminal with that one.
void DrawShellEntries(App& app);
/// There is a shell in front, so the three below have something to do.
bool HasTerminal();
/// Ends the shell in front with what runs in it. After the last one the panel closes, as in VS Code.
void KillTerminal(App& app);
/// Forgets the lines of the shell in front, and asks it for an empty screen.
void ClearTerminal(App& app);
/// Opens the search over the lines of the shell in front.
void FindInTerminal(App& app);
/// Shows what the script prints, which has just started.
void ShowScriptOutput();
/// The shells that are open, with the last lines and the folder of each one, for the session.
Json KeepTerminals();
/// Lets go of the programs that a keeper has (`keep.programs`): they go on for the next window, or they end. The others end with this one.
void EndTerminals(bool goOn);
/// The programs of these terminals of a session are for another window, which is still there or took them first.
bool HasOtherWindow(const Json& terminals);
/// Opens the shells of a session again. One whose program went on in a keeper has it again. Each of the others is a new one in its folder,
/// with the lines of before above the first prompt.
void RestoreTerminals(App& app, const Json& kept);
/// For the checks: how many shells there are, and the text of the one on the screen.
std::string ShellState();

} // namespace next
