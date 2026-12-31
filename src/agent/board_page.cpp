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
#include <optional>
#include <vector>

namespace next {
namespace {

constexpr float kMostWide = 760, kMark = 26;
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

/// A heading in dark letters on gold or red, so that it is found without reading and without the colour.
void Band(const std::string& label, ImU32 tint = color::kGold) {
    PushText(GetFonts().bold, metric::kText);
    const float width = ImGui::GetContentRegionAvail().x, room = width - 2 * Px(metric::kMargin);
    const ImVec2 size = ImGui::CalcTextSize(label.c_str(), nullptr, false, room), from = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, size.y + Px(10)});
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + width, from.y + size.y + Px(10)}, tint, Px(metric::kSmallCorner));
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

/// One thing that goes on now.
struct WorkRow {
    std::string id;
    std::string title;
    std::string text;
    /// The technical name and what it does, for the tooltip. Empty when the row has all of it.
    std::string tip;
    /// None for work that no agent does, which has a dot.
    std::optional<AgentFace> face;
    bool isAsking = false;
    bool isStuck = false;
};

/// What goes on in one conversation.
struct WorkPart {
    std::string chat;
    std::string title;
    std::vector<WorkRow> rows;
    /// The conversation itself, when it works or asks.
    std::optional<WorkRow> own;
};

WorkPart WorkPartOf(App& app, const Conversation& tab) {
    WorkPart part{app.chat.TabName(tab), tab.Title().empty() ? "New conversation" : tab.Title(), {}, {}};
    const std::vector<RunningAgent>& agents = tab.Lines().Agents();
    std::vector<const BackgroundTask*> tasks = tab.Lines().Background().Shown();
    std::erase_if(tasks, [](const BackgroundTask* task) { return task->ended.has_value(); });
    const BoardPart* board = app.board.PartOf(app, tab);
    const std::vector<BoardWork> told = board ? board->work : std::vector<BoardWork>();
    const auto doingOf = [&](const RunningAgent& agent) { return DoingOf(app, agent, tab.Lines().FindTool(agent.tool)); };
    const auto isTold = [&](const auto& worker) { return std::ranges::any_of(told, [&](const BoardWork& work) { return work.IsOf(worker); }); };

    bool hasOwnWords = false;
    for (const BoardWork& work : told) {
        WorkRow row{std::format("{}/work{}", part.chat, part.rows.size()), work.title, work.text, "", {}};
        const auto agent = std::ranges::find_if(agents, [&](const RunningAgent& each) { return work.IsOf(each); });
        const auto task = std::ranges::find_if(tasks, [&](const BackgroundTask* each) { return work.IsOf(*each); });
        if (agent != agents.end()) row.tip = agent->name + "\n" + doingOf(*agent), row.face = FaceOf(agent->name);
        else if (task != tasks.end()) row.tip = (*task)->about + "\n" + StateText(**task);
        else if (!work.agent.empty()) continue;
        else hasOwnWords = true;
        part.rows.push_back(std::move(row));
    }
    for (const RunningAgent& agent : agents) {
        if (!isTold(agent)) part.rows.push_back({part.chat + "/" + agent.task, agent.about.empty() ? agent.name : agent.about, doingOf(agent), agent.name, FaceOf(agent.name)});
    }
    for (const BackgroundTask* task : tasks) {
        // An agent that waits for its command says so in its own row.
        const bool isOfAgent = !task->owner.empty() && std::ranges::contains(agents, task->owner, &RunningAgent::task);
        if (!isOfAgent && !isTold(*task)) part.rows.push_back({part.chat + "/" + task->id, task->about.empty() ? "A command in the background" : task->about, StateText(*task), "", {}});
    }
    // What it wrote about its own work says more than "Working".
    if (!tab.Questions().empty()) part.own = WorkRow{part.chat, part.title, "Asks you something", "", MainFace(), true};
    else if (tab.IsWorking() && !hasOwnWords) part.own = WorkRow{part.chat, part.title, "Working", "", MainFace()};
    return part;
}

/// A face or a dot, what it is, and under it what it does now. A click opens its conversation.
void DrawWork(App& app, const WorkRow& row, const std::string& chat) {
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float left = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2);
    draw->ChannelsSetCurrent(1);
    const ImVec2 mark{from.x + Px(9), from.y + ImGui::GetTextLineHeight() / 2 + Px(1.5f)};
    if (row.face) DrawFace(draw, mark, Px(18), *row.face);
    else draw->AddCircleFilled(mark, Px(4), row.isStuck ? color::kRed : color::kBlue);
    ImGui::SetCursorPosX(left + Px(kMark));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(metric::kMargin), Px(3)));
    ImGui::BeginGroup();
    PushText(GetFonts().bold, metric::kText);
    Wrapped(row.title, row.isStuck ? color::kRed : color::kBlue);
    ImGui::PopFont();
    if (!row.text.empty()) Wrapped(row.text, row.isAsking ? color::kGold : color::kText);
    ImGui::EndGroup();
    ImGui::PopStyleVar();
    const float height = ImGui::GetItemRectSize().y;
    const ImVec2 next = ImGui::GetCursorPos();
    ImGui::SetCursorScreenPos(from);
    ImGui::PushID(row.id.c_str());
    if (ImGui::InvisibleButton("##work", {width, height})) app.OpenDocument(chat);
    ImGui::PopID();
    NameItem(row.title);
    Tooltip((row.tip + (row.tip.empty() ? "" : "\n") + "Click to open the conversation").c_str());
    draw->ChannelsSetCurrent(0);
    if (ImGui::IsItemHovered()) draw->AddRectFilled({from.x - Px(4), from.y - Px(3)}, {from.x + width, from.y + height + Px(3)}, color::kHover, Px(metric::kSmallCorner));
    draw->ChannelsMerge();
    ImGui::SetCursorPos(next);
    Space(2);
}

/// A conversation that only the person can move: since when, what it needs and what it said last.
void DrawStuck(App& app, Conversation& tab) {
    const std::string chat = app.chat.TabName(tab), last = tab.LastLine();
    const std::string title = tab.Title().empty() ? "New conversation" : tab.Title();
    DrawWork(app, WorkRow{chat + "/stuck", title, StuckText(tab) + (last.empty() ? "" : "\nIt said last: " + last), "", {}, false, true}, chat);
    ImGui::PushID(chat.c_str());
    ImGui::Indent(Px(kMark));
    if (TextButton(icon::kPause, "Let it rest")) tab.LetRest();
    NameItem("Let it rest: " + title);
    Tooltip("The editor leaves it alone until you write to it");
    ImGui::Unindent(Px(kMark));
    ImGui::PopID();
    Space(4);
}

void DrawWorkParts(App& app, const std::vector<WorkPart>& parts) {
    for (const WorkPart& part : parts) {
        // With several conversations each one is the heading of its work.
        const bool isHeading = parts.size() > 1;
        if (isHeading && part.own) DrawWork(app, *part.own, part.chat);
        else if (isHeading) Muted(part.title.c_str()), NameItem(part.title);
        if (isHeading) ImGui::Indent(Px(kMark));
        for (const WorkRow& row : part.rows) DrawWork(app, row, part.chat);
        if (isHeading) ImGui::Unindent(Px(kMark));
        else if (part.own) DrawWork(app, *part.own, part.chat);
    }
    if (parts.empty()) Muted("Nothing is in progress now");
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
    if (!item.isOfEditor) {
        ImGui::SameLine();
        if (TextButton(icon::kTrash2, "Remove") && isSettled) return void(m_removed = std::make_shared<BoardItem>(item));
        Tooltip("Take it off the board. The conversation gets no answer, and cannot bring the same question back");
    }
    if (!sends || !hasText || !isSettled) return;
    // Only a click opens a step.
    if (item.isOfEditor && std::ranges::contains(item.options, item.draft)) return app.Notify(LogLevel::Warning, "Board", "Use the button for this answer");
    Answer(app, item, std::string(item.draft));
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

void BoardPage::DrawButtons(App& app) {
    std::string chosen;
    const float width = ImGui::GetContentRegionAvail().x, gap = Px(metric::kMargin);
    float used = 0;
    for (const ModCommand& command : app.mods.Commands()) {
        if (!command.isOnBoard) continue;
        const float wide = ImGui::CalcTextSize(Labeled(icon::kZap, command.title.c_str()).c_str()).x + 2 * ImGui::GetStyle().FramePadding.x;
        if (used > 0 && used + gap + wide <= width) ImGui::SameLine(0, gap), used += gap + wide;
        else used = wide;
        ImGui::PushID(command.id.c_str());
        if (TextButton(icon::kZap, command.title.c_str())) chosen = command.id;
        ImGui::PopID();
    }
    if (used > 0) Space(2);
    if (!chosen.empty()) app.mods.RunCommand(app, chosen);
}

void BoardPage::Draw(App& app) {
    if (!GetSettings().On("agent.board")) return Muted("The board is off. Settings > Agent > Board turns it on");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kWideMargin)));
    ImGui::BeginChild("##board", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::BeginChild("##column", {std::min(ImGui::GetContentRegionAvail().x, Px(kMostWide)), 0}, ImGuiChildFlags_AutoResizeY);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(metric::kMargin), Px(6)));

    if (const auto removed = std::exchange(m_removed, nullptr)) app.board.Remove(*removed), m_open.clear();
    const std::vector<BoardPart*> parts = app.board.Parts(app);
    size_t queued = 0, items = 0;
    std::vector<WorkPart> work;
    std::vector<std::string> named;
    for (const auto& tab : app.chat.Tabs()) {
        WorkPart part = WorkPartOf(app, *tab);
        for (const WorkRow& row : part.rows) named.push_back(row.title + ": " + row.text);
        if (part.own) named.push_back(part.own->title + ": " + part.own->text);
        if (part.own || !part.rows.empty()) work.push_back(std::move(part));
    }
    std::vector<std::string> steps;
    for (const BoardPart* part : parts) {
        queued += part->queue.size(), items += part->waiting.size();
        for (const BoardLine& line : part->steps) steps.push_back(line.text);
    }
    const size_t waiting = app.board.Waiting(app);
    const std::vector<Conversation*> stuck = Board::Stuck(app);
    std::vector<std::string> still;
    for (const Conversation* tab : stuck) still.push_back(tab->Title() + ": " + StuckText(*tab));
    m_state = std::format(R"("boardWaiting":{},"boardItems":{},"boardAgents":{},"boardWork":{},"boardQueue":{},"boardOpen":{},"boardSteps":{},"boardStuck":{})", waiting, items, named.size(), Json(named).dump(-1, ' ', false, Json::error_handler_t::replace), queued, Quoted(m_open), Json(steps).dump(-1, ' ', false, Json::error_handler_t::replace), Json(still).dump(-1, ' ', false, Json::error_handler_t::replace));
    DrawButtons(app);
    Muted(std::format("{} at work · {} waiting for you · {} in the queue", named.size(), waiting, queued).c_str());

    if (!stuck.empty()) {
        Space(2);
        Band(std::format("▲ STANDS STILL WITH WORK LEFT: {}", stuck.size()), color::kRed);
        for (Conversation* tab : stuck) DrawStuck(app, *tab);
    }
    if (items) {
        Space(2);
        if (waiting) Band(std::format("▲ WAITING FOR YOU: {}", waiting));
        for (BoardPart* part : parts)
            for (BoardItem& item : part->waiting) DrawItem(app, item, part->chat + "/" + item.id);
    }
    Line();
    DrawWorkParts(app, work);
    if (queued) {
        Line();
        Muted(std::format("Queue: {}", queued).c_str());
        size_t number = 0;
        for (const BoardPart* part : parts)
            for (const std::string& each : part->queue) Entry(std::format("{}.", ++number).c_str(), each, color::kFaint, color::kText);
    }
    if (std::ranges::any_of(parts, [](const BoardPart* part) { return !part->steps.empty() || !part->lines.empty(); })) Line();
    const auto draw = [](const BoardLine& line) { Entry(line.look == "good" ? "▼" : line.look.empty() ? "–" : "▲", line.text, TintOf(line.look), line.look.empty() ? color::kMuted : color::kText); };
    for (const BoardPart* part : parts) std::ranges::for_each(part->steps, draw), std::ranges::for_each(part->lines, draw);

    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::EndChild();
}

std::string BoardPage::State() const { return m_state; }

} // namespace next
