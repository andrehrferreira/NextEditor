#pragma once
#include "ui/theme.h"
#include <initializer_list>
#include <string>
#include <string_view>

namespace next {

/// True when `text` contains `query`, ignoring case. An empty query matches everything.
bool Matches(std::string_view text, std::string_view query);

/// Checkbox with an edge, so that an empty one is seen over a block.
bool Checkbox(const char* label, bool* value);

/// While it lives, the buttons and fields are 26 high, as VS Code has those that are not inside a row.
struct FieldRow {
    FieldRow();
    ~FieldRow();
};

/// Square button with only an icon, in the middle of what is already on the line. The tooltip is its name, so it is required.
bool IconButton(const char* id, const char* icon, const char* tooltip, bool active = false, bool enabled = true);
/// The button that copies something. Returns if it was pressed, and says for a moment that it did.
bool CopyButton(const char* id, const char* tooltip);
/// The mouse is over this part of the window, also while a button on it is held down. A button that only shows then would go
/// away under the mouse, and its click would never end.
bool IsOver(ImVec2 from, ImVec2 to);
/// Button with icon and text, or with only text when the icon is empty.
bool TextButton(const char* icon, const char* text, bool primary = false, float width = 0);
bool SearchField(const char* id, const char* hint, std::string& text, float width);
/// Name of a value on the left, under the title of its section when the panel has sections; the next control fills the rest of the line.
void FieldLabel(const char* name);
/// Same, for a value that is only read.
void ReadOnlyField(const char* name, const char* value);
void Tinted(const char* text, ImU32 tint);
/// Field with a list of choices, with the same arrow as the rest. Ends with ImGui::EndCombo when it returns true.
bool BeginSelect(const char* id, const char* shown);
/// Dark plate behind controls drawn over a picture.
void Plate(ImVec2 from, ImVec2 size);
/// Row of tabs inside a panel. Changes and returns the chosen one.
int TabRow(const char* id, int current, std::initializer_list<const char*> names);
/// Joins icon and text for buttons, tabs and entries of lists.
std::string Labeled(const char* icon, std::string_view text);
/// Text between quotes for JSON.
std::string Quoted(std::string_view text);

/// Header of a section that opens and closes, one row high. The arrow is in a column of its own.
bool Section(const char* title);
/// Entry of a menu, with its height and the column of its icon.
/// Begin a menu with the padding of VS Code, whatever the window that opens it has. They end with ImGui::EndPopup.
bool BeginMenuPopup(const char* id);
bool BeginContextMenu(const char* id = nullptr);
/// Same, for a menu in a bar. Ends with ImGui::EndMenu.
bool BeginMenuOf(const char* name, bool enabled = true);
bool MenuEntry(const char* label, const char* icon = nullptr, const char* keys = nullptr, bool selected = false, bool enabled = true);
/// Same, with a line below that says what it does. Both lines are one entry.
bool MenuEntryWithDetail(const char* label, const char* detail, const char* icon = "", const char* keys = "");
void Muted(const char* text);
/// A muted line inside of a section, in line with the names of its fields.
void SectionNote(const char* text);
/// Tooltip for the last item, shown after the usual delay.
void Tooltip(const char* text);
/// Message in the middle of an empty list, saying what to do next.
void EmptyState(const char* icon, const char* title, const char* detail);
/// Text cut with an ellipsis at `width`, drawn at the cursor.
void ClippedText(const char* text, float width, ImU32 color);
/// Moves the cursor so that the next `width` pixels end at the right edge of the line.
void AlignRight(float width);

} // namespace next
