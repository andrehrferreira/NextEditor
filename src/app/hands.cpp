#include "app/hands.h"
#include "ui/item_names.h"
#include "ui/key_names.h"
#include <algorithm>
#include <cstdlib>
#include <imgui_internal.h>
#include <optional>
#include <sstream>

namespace next {
namespace {

constexpr int kDragFrames = 8;
/// Frames that a click follows an item that moves or is away, and gives up then.
constexpr int kClickFrames = 60;
/// ImGui takes what the mouse did in the frames after it, one button for each.
constexpr int kAgentStays = 10;
/// The last frame in which an agent used the window.
int lastOfAgent = -kAgentStays - 1;
constexpr std::string_view kWithPlace[] = {"click", "double", "right", "drag", "drag-right", "drag-middle", "press-right", "release-right", "move"};
constexpr std::string_view kOthers[] = {"wheel", "hold", "release", "key", "type"};

/// Reads a position, or the name of an item in quotes. Returns what is wrong with it.
std::string ReadPlace(std::istringstream& words, ImVec2& place, std::string& name) {
    if ((words >> std::ws).peek() != '"') return words >> place.x >> place.y ? "" : "a place is two numbers, or a name in quotes";
    words.get();
    std::getline(words, name, '"');
    const std::optional<ImVec2> found = FindItem(name);
    if (!found) return "nothing on the window is named " + name;
    place = *found;
    return "";
}

/// "ctrl+z": modifiers go down first and everything goes up again in the next frame.
std::string SendKeys(const std::string& keys) {
    std::istringstream parts(keys);
    std::string part;
    std::vector<ImGuiKey> pressed;
    while (std::getline(parts, part, '+')) {
        pressed.push_back(KeyNamed(part));
        if (pressed.back() == ImGuiKey_None) return "there is no key " + part;
    }
    ImGuiIO& io = ImGui::GetIO();
    for (const ImGuiKey key : pressed) io.AddKeyEvent(key, true);
    for (const ImGuiKey key : pressed) io.AddKeyEvent(key, false);
    return "";
}

} // namespace

bool Hands::Knows(std::string_view verb) { return std::ranges::contains(kWithPlace, verb) || std::ranges::contains(kOthers, verb); }

void Hands::Queue(ImVec2 place, int down) { m_moves.push_back({place.x, place.y, down, m_button}); }

std::string Hands::Begin(const std::string& step) {
    std::istringstream words(step);
    std::string verb, rest;
    words >> verb;
    if (!std::ranges::contains(kWithPlace, verb)) std::getline(words >> std::ws, rest);
    if (verb == "wheel") return ImGui::GetIO().AddMouseWheelEvent(0, static_cast<float>(std::atof(rest.c_str()))), "";
    if (verb == "key") return SendKeys(rest);
    if (verb == "type") return ImGui::GetIO().AddInputCharactersUTF8(rest.c_str()), "";
    if (verb == "hold" || verb == "release") {
        const ImGuiKey key = KeyNamed(rest);
        if (key == ImGuiKey_None) return "there is no key " + rest;
        ImGui::GetIO().AddKeyEvent(key, verb == "hold");
        std::erase(m_held, key);
        if (verb == "hold") m_held.push_back(key);
        return "";
    }
    ImVec2 from, to;
    std::string goal;
    m_item.clear();
    const bool isDrag = verb.starts_with("drag");
    if (const std::string problem = ReadPlace(words, from, m_item); !problem.empty()) return problem;
    if (const std::string problem = isDrag ? ReadPlace(words, to, goal) : ""; !problem.empty()) return problem;
    m_button = verb.ends_with("right") ? ImGuiMouseButton_Right : verb == "drag-middle" ? ImGuiMouseButton_Middle : ImGuiMouseButton_Left;
    if (!m_item.empty() && (verb == "click" || verb == "right")) return m_click = Click::Going, m_at = kOutside, m_frames = 0, "";
    Queue(from, -1);
    if (verb == "press-right") Queue(from, 1);
    if (verb == "release-right") Queue(from, 0);
    for (int i = 0; i < (verb == "double" ? 2 : verb == "click" || verb == "right" ? 1 : 0); ++i) Queue(from, 1), Queue(from, 0);
    if (!isDrag) return "";
    Queue(from, 1);
    for (int i = 1; i <= kDragFrames; ++i) Queue({from.x + (to.x - from.x) * static_cast<float>(i) / kDragFrames, from.y + (to.y - from.y) * static_cast<float>(i) / kDragFrames}, -1);
    Queue(to, 0);
    return "";
}

void Hands::Press(bool isDown) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(m_at.x, m_at.y);
    io.AddMouseButtonEvent(m_button, isDown);
    m_pressed = isDown ? m_button : -1;
}

bool Hands::HasClicked() const {
    const std::optional<ItemPlace> item = FindPlace(m_item);
    if (item && item->Has(m_at)) return true;
    // It is somewhere else, or away, and that can be what the click did. A second click would undo the first one, so only what
    // surely did not work counts as that.
    if (!m_grip) return !item || m_button == ImGuiMouseButton_Left; // it acted when it was pressed; menus of the right button open at the release
    return ImGui::GetCurrentContext()->HoveredId == m_grip && !(item && m_isGripItem); // rows that moved up can have the id of each other
}

bool Hands::AdvanceClick() {
    const std::optional<ItemPlace> item = FindPlace(m_item);
    const bool isUnder = item && item->Has(m_at);
    if (m_click == Click::Pressed && isUnder) {
        const ImGuiContext& context = *ImGui::GetCurrentContext();
        m_grip = context.ActiveIdIsJustActivated && !context.ActiveIdHasBeenPressedBefore ? context.ActiveId : 0;
        m_isGripItem = m_grip == item->id;
        return m_click = Click::Released, Press(false), true;
    }
    if (m_click == Click::Released && HasClicked()) return m_click = Click::None, false;
    if (m_click == Click::Pressed) m_at = kOutside, Press(false); // on something else, where only a release would do harm
    else if (m_click == Click::Going && isUnder) return m_at = item->Middle(), m_click = Click::Pressed, Press(true), true;
    else if (item) m_at = item->Middle(), ImGui::GetIO().AddMousePosEvent(m_at.x, m_at.y);
    m_click = Click::Going;
    if (++m_frames <= kClickFrames) return true;
    m_click = Click::None;
    m_problem = "the click did not reach " + m_item + (item ? ", which moved each time" : ", which went away");
    return false;
}

bool Hands::WillPress() const {
    if (m_click == Click::None) return !m_moves.empty() && m_moves.front().down == 1;
    const std::optional<ItemPlace> item = m_click == Click::Going ? FindPlace(m_item) : std::nullopt;
    return item && item->Has(m_at);
}

ImVec2 Hands::Next() const {
    if (m_click != Click::None) return FindItem(m_item).value_or(m_at);
    if (m_moves.empty()) return {};
    const std::optional<ImVec2> found = m_item.empty() ? std::nullopt : FindItem(m_item);
    return found ? *found : ImVec2(m_moves.front().x, m_moves.front().y);
}

bool Hands::Advance() {
    if (m_click != Click::None) return AdvanceClick();
    if (m_moves.empty()) return false;
    const ImVec2 place = Next();
    const Move old = m_moves.front();
    for (Move& each : m_moves) // what follows at the same place goes along
        if (each.x == old.x && each.y == old.y) each.x = place.x, each.y = place.y;
    const Move move = m_moves.front();
    m_moves.erase(m_moves.begin());
    if (move.down >= 0) m_item.clear();
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(move.x, move.y);
    if (move.down < 0) return true;
    io.AddMouseButtonEvent(move.button, move.down == 1);
    m_pressed = move.down ? move.button : -1;
    return true;
}

void Hands::LetGo() {
    m_moves.clear();
    m_click = Click::None;
    ImGuiIO& io = ImGui::GetIO();
    if (m_pressed >= 0) io.AddMouseButtonEvent(m_pressed, false);
    for (const ImGuiKey key : m_held) io.AddKeyEvent(key, false);
    m_pressed = -1;
    m_held.clear();
}

void NoteAgentInput() { lastOfAgent = ImGui::GetFrameCount(); }
bool IsAgentInput() { return ImGui::GetFrameCount() - lastOfAgent <= kAgentStays; }

} // namespace next
