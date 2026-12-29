#include "agent/board_page.h"
#include "agent/board.h"
#include "agent/conversation.h"
#include "agent/draw_entries.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

constexpr float kMostWide = 760, kMark = 22;
/// A click this soon after an item came was for what was there before, in seconds.
constexpr double kSettles = 0.5;

void Space(float height) { ImGui::Dummy({0, Px(height)}); }

/// Text that goes on in the next line, from the cursor to the right side of the column.
void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
    ImGui::TextUnformatted(text.c_str(), text.c_str() + text.size());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

/// A mark, and a text whose lines all stay to the right of it.
void Entry(const char* mark, const std::string& text, ImU32 markTint, ImU32 tint) {
    const float left = ImGui::GetCursorPosX();
    Tinted(mark, markTint);
    ImGui::SameLine(left + Px(kMark));
    ImGui::BeginGroup();
    Wrapped(text, tint);
    ImGui::EndGroup();
}

void Line() {
    Space(4);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(from, {from.x + ImGui::GetContentRegionAvail().x, from.y}, color::kLine, Px(1));
    Space(4);
}

/// A heading in dark letters on gold, so that it is found without reading and without the colour.
void Band(const std::string& label) {
    PushText(GetFonts().bold, metric::kText);
    const float width = ImGui::GetContentRegionAvail().x, room = width - 2 * Px(metric::kMargin);
    const ImVec2 size = ImGui::CalcTextSize(label.c_str(), nullptr, false, room), from = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, size.y + Px(10)});
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + width, from.y + size.y + Px(10)}, color::kGold, Px(metric::kSmallCorner));
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {from.x + Px(metric::kMargin), from.y + Px(5)}, color::kBackground, label.c_str(), nullptr, room);
    ImGui::PopFont();
}

/// A button whose text takes more lines when the column is narrow.
bool Choice(const std::string& text, float left) {
    const float side = Px(metric::kWideMargin), room = std::max(left - 2 * side, Px(40));
    const ImVec2 size = ImGui::CalcTextSize(text.c_str(), nullptr, false, room), from = ImGui::GetCursorScreenPos();
    const ImVec2 whole(size.x + 2 * side, std::max(size.y + Px(8), Px(metric::kField)));
    const bool pressed = ImGui::InvisibleButton(("##" + text).c_str(), whole);
    NameItem(text);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 to{from.x + whole.x, from.y + whole.y};
    draw->AddRectFilled(from, to, ImGui::IsItemHovered() ? color::kSelection : color::kSurface, Px(metric::kSmallCorner));
    draw->AddRect(from, to, color::kLine, Px(metric::kSmallCorner));
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {from.x + side, from.y + (whole.y - size.y) * 0.5f}, color::kText, text.c_str(), nullptr, room + 1);
    return pressed;
}

ImU32 TintOf(const std::string& look) { return look == "good" ? color::kGreen : look == "warning" ? color::kGold : look == "bad" ? color::kRed : color::kMuted; }

/// A face, a name and what it does now. A click opens its conversation.
void DrawWorker(App& app, const std::string& id, const std::string& chat, const AgentFace& face, const std::string& name, const std::string& doing) {
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float left = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    DrawFace(draw, {from.x + Px(10), from.y + Px(metric::kLine) / 2}, Px(18), face);
    ImGui::SetCursorPosX(left + Px(kMark + 6));
    ImGui::BeginGroup();
    PushText(GetFonts().bold, metric::kText);
    Wrapped(name, color::kText);
    ImGui::PopFont();
    if (!doing.empty()) Wrapped(doing, color::kMuted);
    ImGui::EndGroup();
    const float height = ImGui::GetItemRectSize().y;
    const ImVec2 next = ImGui::GetCursorPos();
    ImGui::SetCursorScreenPos(from);
    ImGui::PushID(id.c_str());
    if (ImGui::InvisibleButton("##worker", {width, height})) app.OpenDocument(chat);
    ImGui::PopID();
    NameItem(name);
    Tooltip("Open the conversation");
    draw->ChannelsSetCurrent(0);
    if (ImGui::IsItemHovered()) draw->AddRectFilled({from.x - Px(4), from.y - Px(2)}, {from.x + width, from.y + height + Px(2)}, color::kHover, Px(metric::kSmallCorner));
    draw->ChannelsMerge();
    ImGui::SetCursorPos(next);
    ImGui::Dummy({0, 0});
}

} // namespace

void BoardPage::Answer(App& app, BoardItem& item, const std::string& answer) {
    if (const std::string problem = app.board.Answer(item, answer); !problem.empty()) return app.Notify(LogLevel::Warning, "Board", problem);
    m_open.clear();
}

void BoardPage::DrawAnswers(App& app, BoardItem& item) {
    if (!item.detail.empty()) Wrapped(item.detail, color::kMuted);
    if (!item.look.empty() && TextButton(icon::kEye, ("Look at " + item.look).c_str())) OpenLink(app, item.look);
    const bool isSettled = ImGui::GetTime() >= item.since + kSettles;
    const float width = ImGui::GetContentRegionAvail().x, gap = Px(metric::kMargin);
    float used = 0;
    for (const std::string& option : item.options) {
        const float wide = std::min(ImGui::CalcTextSize(option.c_str()).x + 2 * Px(metric::kWideMargin), width);
        if (used > 0 && used + gap + wide <= width) ImGui::SameLine(0, gap), used += gap + wide;
        else used = wide;
        if (Choice(option, width) && isSettled) return Answer(app, item, option);
    }
    ImGui::SetNextItemWidth(width);
    const FieldRow row;
    bool sends = ImGui::InputTextWithHint("##answer", "Or write your answer", &item.draft, ImGuiInputTextFlags_EnterReturnsTrue);
    NameItem("Answer");
    if (ImGui::IsItemEdited()) app.board.Changed();
    const bool hasText = item.draft.find_first_not_of(" \t") != std::string::npos;
    ImGui::BeginDisabled(!hasText);
    sends |= TextButton(icon::kSend, "Send", true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (TextButton(icon::kX, "Close")) m_open.clear();
    if (sends && hasText && isSettled) Answer(app, item, std::string(item.draft));
}

void BoardPage::DrawItem(App& app, BoardItem& item, const std::string& key) {
    const bool isOpen = m_open == key, isAnswered = !item.answer.empty();
    ImGui::PushID(key.c_str());
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float left = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
    ImGui::BeginGroup();
    Entry(isOpen ? icon::kChevronDown : isAnswered ? icon::kCheck : icon::kChevronRight, item.text, isAnswered ? color::kGreen : color::kGold, isAnswered && !isOpen ? color::kMuted : color::kText);
    if (isAnswered && !isOpen) {
        ImGui::SetCursorPosX(left + Px(kMark));
        Wrapped((item.isSent ? "You answered: " : "Goes out in a moment: ") + item.answer, color::kMuted);
    }
    ImGui::EndGroup();
    const float height = ImGui::GetItemRectSize().y;
    const ImVec2 next = ImGui::GetCursorPos();
    ImGui::SetCursorScreenPos(from);
    if (ImGui::InvisibleButton("##item", {width, height})) m_open = isOpen ? "" : key;
    NameItem(item.text);
    if (!isOpen) Tooltip(isAnswered ? "Click to change the answer" : "Click to answer");
    if (ImGui::IsItemHovered()) ImGui::GetWindowDrawList()->AddRect({from.x - Px(4), from.y - Px(3)}, {from.x + width, from.y + height + Px(3)}, color::kSelection, Px(metric::kSmallCorner));
    ImGui::SetCursorPos(next);
    ImGui::Dummy({0, 0});
    if (isOpen) {
        ImGui::Indent(Px(kMark));
        DrawAnswers(app, item);
        ImGui::Unindent(Px(kMark));
        Space(4);
    }
    ImGui::PopID();
}

void BoardPage::DrawAgents(App& app) {
    bool isAnyone = false;
    for (const auto& tab : app.chat.Tabs()) {
        const std::vector<RunningAgent>& agents = tab->Lines().Agents();
        if (!tab->IsWorking() && agents.empty()) continue;
        isAnyone = true;
        const std::string chat = app.chat.TabName(*tab), title = tab->Title().empty() ? "New conversation" : tab->Title();
        DrawWorker(app, chat, chat, MainFace(), title, !tab->Questions().empty() ? "Asks you something" : tab->IsWorking() ? "Working" : "Waits for its agents");
        ImGui::Indent(Px(kMark));
        for (const RunningAgent& agent : agents) DrawWorker(app, chat + agent.tool, chat, FaceOf(agent.name), agent.name, DoingOf(app, agent, tab->Lines().FindTool(agent.tool)));
        ImGui::Unindent(Px(kMark));
    }
    if (!isAnyone) Muted("No agent works now");
}

void BoardPage::DrawButtons(App& app) {
    std::string chosen;
    for (const ModCommand& command : app.mods.Commands()) {
        if (!command.isOnBoard) continue;
        ImGui::PushID(command.id.c_str());
        if (TextButton(icon::kZap, command.title.c_str())) chosen = command.id;
        ImGui::PopID();
    }
    if (!chosen.empty()) app.mods.RunCommand(app, chosen);
}

void BoardPage::Draw(App& app) {
    if (!GetSettings().On("agent.board")) return Muted("The board is off. Settings > Agent > Board turns it on");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kWideMargin)));
    ImGui::BeginChild("##board", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::BeginChild("##column", {std::min(ImGui::GetContentRegionAvail().x, Px(kMostWide)), 0}, ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(metric::kMargin), Px(6)));

    const std::vector<BoardPart*> parts = app.board.Parts(app);
    size_t agents = 0, queued = 0, items = 0;
    for (const auto& tab : app.chat.Tabs()) agents += tab->Lines().Agents().size();
    for (const BoardPart* part : parts) queued += part->queue.size(), items += part->waiting.size();
    const size_t waiting = app.board.Waiting(app);
    m_state = std::format(R"("boardWaiting":{},"boardItems":{},"boardAgents":{},"boardQueue":{},"boardOpen":{})", waiting, items, agents, queued, Quoted(m_open));
    Muted(std::format("{} {} · {} waiting for you · {} in the queue", agents, agents == 1 ? "agent" : "agents", waiting, queued).c_str());

    if (items) {
        Space(2);
        if (waiting) Band(std::format("▲ WAITING FOR YOU: {}", waiting));
        for (BoardPart* part : parts)
            for (BoardItem& item : part->waiting) DrawItem(app, item, part->chat + "/" + item.id);
    }
    Line();
    DrawAgents(app);
    if (queued) {
        Line();
        Muted(std::format("Queue: {}", queued).c_str());
        size_t number = 0;
        for (const BoardPart* part : parts)
            for (const std::string& each : part->queue) Entry(std::format("{}.", ++number).c_str(), each, color::kFaint, color::kText);
    }
    if (std::ranges::any_of(parts, [](const BoardPart* part) { return !part->lines.empty(); })) Line();
    for (const BoardPart* part : parts)
        for (const BoardLine& line : part->lines) Entry(line.look == "good" ? "▼" : line.look.empty() ? "–" : "▲", line.text, TintOf(line.look), line.look.empty() ? color::kMuted : color::kText);
    DrawButtons(app);

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
}

std::string BoardPage::State() const { return m_state; }

} // namespace next
