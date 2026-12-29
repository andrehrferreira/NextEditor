#pragma once
#include <imgui.h>
#include <optional>
#include <string>
#include <string_view>

namespace next {

/// Where the things on the window are, by the name that a person reads on them, so that the checks of the editor do not
/// depend on positions. Nothing is noted, and nothing is paid, until NoteItems.

/// Starts to note every item from the next frame on.
void NoteItems();
/// Forgets the items of the last frame. Call it before drawing one.
void ForgetItems();
/// Names the block of the workbench that is open now, such as "center2". It counts until the items are forgotten.
void NameBlock(std::string_view name);
/// Gives the last item another name, for one that draws its own text or has only an icon.
void NameItem(std::string_view name);
/// Gives the fields that come next the label of their row: "Location", and "Location:2" for its second number.
void NameRow(std::string_view label);
/// The part of an item that can be seen in this frame.
struct ItemPlace {
    ImVec2 from;
    ImVec2 to;
    ImGuiID id = 0;
    ImVec2 Middle() const { return {(from.x + to.x) / 2, (from.y + to.y) / 2}; }
    bool Has(ImVec2 point) const { return point.x >= from.x && point.y >= from.y && point.x < to.x && point.y < to.y; }
};
/// An item by its name: "Save", "Details/Location" inside of a panel, "##scale" for its id, and "Save:2" for the second one
/// from the top of the drawing.
std::optional<ItemPlace> FindPlace(std::string_view name);
/// Its middle.
std::optional<ImVec2> FindItem(std::string_view name);
/// All that can be seen, as JSON: [["Details", "Location", 1700, 193], …].
std::string ItemNames();

} // namespace next
