#pragma once
#include "settings/settings.h"
#include "ui/theme.h"
#include <functional>
#include <imgui.h>
#include <string_view>
#include <vector>

namespace next {

class App;

/// One action of the editor, declared once. Menu, search, keyboard and --step all read this list.
struct Command {
    const char* id;
    const char* title;
    const char* icon;
    /// Keys until the person chooses others in the settings.
    ImGuiKeyChord keys;
    std::function<void(App&)> run;
    /// Empty when the command is always available.
    std::function<bool(const App&)> available;
    /// Empty when the command is not a switch.
    std::function<bool(const App&)> checked;
    /// The second step of keys such as "Ctrl+K V", 0 for one step.
    ImGuiKeyChord then = 0;
    /// Its keys count only while the text of a file has the keyboard, and again and again while they are held.
    bool isOfText = false;
};

const std::vector<Command>& Commands();
const Command* FindCommand(std::string_view id);
bool IsAvailable(const App& app, const Command& command);
/// A command as an icon. The tooltip carries its keys. Nothing when the command does not exist here.
void CommandButton(App& app, const char* id);
/// Width of a command in a row, with its space.
inline constexpr float kCommandWidth = metric::kAction + metric::kGap;
/// Commands as icons side by side, in the middle of the height.
void DrawCommandRow(App& app, std::initializer_list<const char*> ids, ImVec2 from, float height);
/// Runs the command when it is available. Returns false when it is unknown or unavailable.
bool RunCommand(App& app, std::string_view id);
/// Runs the command whose keys were pressed. Plain letters are ignored while the user types.
void HandleShortcuts(App& app);
/// Menu entry of a command. `title` replaces the title, for entries such as "Undo Move Floor".
void CommandMenuItem(App& app, std::string_view id, const char* title = nullptr);
/// Text of the keys in use, as they are on the keyboard of the person. Empty when the command has none.
std::string KeysText(const Command& command);
/// Keys as the settings keep them, "Ctrl+`", as they are on the keyboard of the person, "Ctrl+'" in Brazil.
std::string ShownKeys(const std::string& kept);
/// If a command has these keys, other than one that needs the text of a file.
bool IsShortcut(ImGuiKeyChord keys);
/// "Undo  (Ctrl+Z)", for a tooltip.
std::string TitleWithKeys(std::string_view id);
/// The keys pressed in this frame, or none while only Ctrl, Shift or Alt is down.
ImGuiKeyChord PressedKeys();
/// The shortcuts as settings, one for each command.
SettingSection ShortcutSettings();

} // namespace next
