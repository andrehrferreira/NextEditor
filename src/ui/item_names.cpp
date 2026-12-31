#include "ui/item_names.h"
#include "app/app.h"
#include "ui/widgets.h"
#include <cctype>
#include <charconv>
#include <format>
#include <imgui_internal.h>
#include <map>
#include <vector>

namespace {

struct Item {
    std::string panel;
    std::string name;
    next::ItemPlace place;
};
std::vector<Item> g_items;
/// Names of the blocks of the workbench whose windows have another one.
std::map<ImGuiID, std::string> g_blocks;
std::string g_row;
/// Where the row is. A list that opens over it has rows of its own.
const ImGuiWindow* g_rowWindow = nullptr;

/// What a person reads: without the part of the id, the icon before it and the keys after it.
std::string_view ReadName(std::string_view label) {
    if (label.starts_with("##")) return label;
    label = label.substr(0, label.find("##"));
    while (!label.empty() && (static_cast<unsigned char>(label[0]) == 0xEE || static_cast<unsigned char>(label[0]) == 0xEF)) label.remove_prefix(std::min<size_t>(3, label.size())); // icons are in the private letters
    label = label.substr(0, label.find('\n'));
    while (label.starts_with(' ')) label.remove_prefix(1);
    label = label.substr(0, label.find("  "));
    while (label.ends_with(' ')) label.remove_suffix(1);
    return label;
}

/// The part of the window that an item is in: "side", "center", "bottom", "agent" or "activity" for the blocks of the
/// workbench, the title for a panel of a mod, and the name of the window for the others.
std::string PanelOf(const ImGuiWindow* window) {
    const std::string mark = "/##document" + std::string(next::kPanelDocument);
    if (std::string_view(window->Name).contains(mark)) {
        while (window->ParentWindow && std::string_view(window->ParentWindow->Name).contains(mark)) window = window->ParentWindow;
        const std::string_view name = window->Name, panel = name.substr(name.find(mark) + mark.size());
        return next::PanelTitle(panel.substr(0, panel.rfind('_')));
    }
    const ImGuiWindow* root = window->RootWindow ? window->RootWindow : window;
    while (window != root && window->ParentWindow != root) window = window->ParentWindow;
    const std::string_view name = window->Name, start = "##workbench/##";
    if (const auto block = g_blocks.find(window->ID); window != root && block != g_blocks.end()) return block->second;
    if (window == root || !name.starts_with(start)) return std::string(ReadName(root->Name));
    return std::string(name.substr(start.size(), name.rfind('_') - start.size()));
}

void Note(std::string_view label) {
    const ImGuiContext& context = *GImGui;
    const ImGuiWindow* window = context.CurrentWindow;
    const std::string_view name = ReadName(label);
    if (!window || name.empty()) return;
    ImRect seen = context.LastItemData.Rect;
    seen.ClipWith(window->ClipRect);
    if (seen.GetWidth() <= 1 || seen.GetHeight() <= 1) return;
    const std::string panel = PanelOf(window);
    const auto add = [&](std::string_view as) { g_items.push_back({panel, std::string(as), {seen.Min, seen.Max, context.LastItemData.ID}}); };
    add(name);
    if (name.starts_with("##") && !g_row.empty() && window == g_rowWindow) add(g_row);
}

} // namespace

// What ImGui calls for each item. @ref Cornut "Dear ImGui Test Engine", imgui_te_engine.cpp
void ImGuiTestEngineHook_ItemAdd(ImGuiContext*, ImGuiID, const ImRect&, const ImGuiLastItemData*) {}
void ImGuiTestEngineHook_ItemInfo(ImGuiContext* context, ImGuiID id, const char* label, ImGuiItemStatusFlags) {
    if (label && context->LastItemData.ID == id) Note(label);
}
void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {}
const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) { return nullptr; }

namespace next {

void NoteItems() { ImGui::GetCurrentContext()->TestEngineHookItems = true; }
void ForgetItems() { g_items.clear(), g_blocks.clear(), g_row.clear(); }
void NameBlock(std::string_view name) { g_blocks[ImGui::GetCurrentWindowRead()->ID] = name; }
void NameRow(std::string_view label) { g_row = label, g_rowWindow = ImGui::GetCurrentWindowRead(); }
void NameItem(std::string_view name) {
    if (ImGui::GetCurrentContext()->TestEngineHookItems) Note(name);
}

std::optional<ItemPlace> FindPlace(std::string_view name) {
    int which = 1;
    if (const size_t mark = name.rfind(':'); mark != std::string_view::npos && std::from_chars(name.data() + mark + 1, name.data() + name.size(), which).ec == std::errc()) name = name.substr(0, mark);
    std::vector<ItemPlace> found;
    for (const Item& item : g_items) {
        if (item.name != name && item.panel + "/" + item.name != name) continue;
        const ImVec2 middle = item.place.Middle();
        if (found.empty() || found.back().Middle().x != middle.x || found.back().Middle().y != middle.y) found.push_back(item.place); // one item can have two names
    }
    if (which < 1 || static_cast<size_t>(which) > found.size()) return std::nullopt;
    return found[static_cast<size_t>(which) - 1];
}

std::optional<ImVec2> FindItem(std::string_view name) {
    const std::optional<ItemPlace> found = FindPlace(name);
    return found ? std::optional(found->Middle()) : std::nullopt;
}

std::string ItemNames() {
    std::string text;
    for (const Item& item : g_items) text += std::format("{}[{},{},{:.0f},{:.0f}]", text.empty() ? "" : ",", Quoted(item.panel), Quoted(item.name), item.place.Middle().x, item.place.Middle().y);
    return "[" + text + "]";
}

} // namespace next
