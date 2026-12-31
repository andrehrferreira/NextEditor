#include "agent/assistant_view.h"
#include "agent/assistant.h"
#include "agent/tool_look.h"
#include "agent/view_parts.h"
#include "app/app.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <ranges>
#include <tuple>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

constexpr float kAgentRow = 40; // two lines, as in the lists of VS Code that have a detail
constexpr size_t kShownAgents = 4;
/// An agent that cannot be stopped is seen this long after its end, in seconds: nothing else on the screen tells that it ended.
constexpr int64_t kEndedFor = 5 * 60;
constexpr size_t kKeptFrames = 200;

/// The agents that cannot be stopped and ended a short time ago, the last one first.
std::vector<const EndedAgent*> EndedNow(const Conversation& tab) {
    std::vector<const EndedAgent*> shown;
    for (const EndedAgent& ended : tab.Lines().Ended() | std::views::reverse)
        if (!ended.agent.canStop && Now() - ended.time < kEndedFor) shown.push_back(&ended);
    return shown;
}

/// Under the mouse, what each number is.
std::string TokenTip(const TokenUse& use) {
    return std::format("\u2191 New input: {} tokens, with what was written to the cache\n\u2193 Output: {} tokens, with the thinking\nRead again from the cache: {} tokens, for about a tenth of the price", WholeCount(use.input), WholeCount(use.output), WholeCount(use.cache));
}
std::string TokenText(const TokenUse& use) { return "\u2191" + ShortCount(use.input) + " \u2193" + ShortCount(use.output); }

} // namespace

void AssistantView::ShowWork(bool shows, bool isWide) {
    m_page = Page::Chat;
    if (isWide) m_hidesWork = !shows;
    m_readsWork = shows && !isWide;
}

void AssistantView::DrawTodos(const Conversation& tab, Place& place, float width) {
    const std::vector<TodoStep>& todos = tab.Lines().Todos();
    const auto done = std::ranges::count(todos, TodoStep::State::Done, &TodoStep::state);
    if (todos.empty() || (static_cast<size_t>(done) == todos.size() && !tab.IsWorking())) return;
    const auto now = std::ranges::find(todos, TodoStep::State::Working, &TodoStep::state);
    const Card card("##todos", width);
    const std::string title = std::format("{}  {} of {}  {}", place.showsTodos ? icon::kChevronDown : icon::kChevronRight, done, todos.size(), place.showsTodos || now == todos.end() ? "done" : now->text);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float inner = ImGui::GetContentRegionAvail().x;
    if (ImGui::InvisibleButton("##title", {inner, ImGui::GetTextLineHeight()})) place.showsTodos = !place.showsTodos;
    NameItem("Steps");
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::IsItemHovered() ? color::kText : color::kMuted);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), from, {from.x + inner, from.y + Px(metric::kLine)}, from.x + inner, title.c_str(), nullptr, nullptr);
    ImGui::PopStyleColor();
    if (!place.showsTodos) return;
    for (const TodoStep& step : todos) {
        const bool isDone = step.state == TodoStep::State::Done, isNow = step.state == TodoStep::State::Working;
        Wrapped(Labeled(isDone ? icon::kCircleCheck : isNow ? icon::kCircleDot : icon::kCircle, step.text), isDone ? color::kFaint : isNow ? color::kText : color::kMuted, metric::kSmallText);
    }
}

void AssistantView::DrawAgentRow(App& app, Conversation& tab, const RunningAgent& agent, float width, Place* place, const EndedAgent* ended, Conversation* own) {
    const bool hasStop = agent.canStop && !ended;
    const float height = Px(kAgentRow), side = Px(6), stop = Px(metric::kAction), text = Px(24), buttons = (place ? stop : 0) + (hasStop ? stop : 0) + (place && hasStop ? Px(2) : 0);
    const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + width, from.y + height};
    const ChatEntry* entry = own ? nullptr : tab.Lines().FindTool(agent.tool);
    const std::string& name = agent.name;
    constexpr const char* kEnds[] = {"Done", "Failed", "Stopped", "Ended"};
    const std::string doing = ended ? kEnds[static_cast<int>(ended->end)] : DoingOf(app, agent, entry), time = TimeText(static_cast<double>(std::max<int64_t>(0, (ended ? ended->time : Now()) - agent.started)));
    const std::string still = ended ? "" : StillText(agent, entry ? &entry->tool : nullptr);
    const bool isShown = place && !own && place->workOwner == name;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImGui::BeginDisabled(!entry && !place && !own);
    const bool isPressed = ImGui::InvisibleButton("##open", {width - buttons - Px(metric::kGap), height});
    ImGui::EndDisabled();
    NameItem(agent.name);
    const std::string click = own ? "\nClick to open its conversation" : place ? isShown ? "\nClick to see the steps of all" : "\nClick to see only its steps" : entry ? "\nClick to see its conversation" : "";
    const TokenUse use = own ? own->Lines().TokensOf("") : tab.Lines().TokensOf(agent.tool);
    // Kimi tells only how full the context is.
    const bool hasUse = use.input + use.output + use.cache > 0;
    const int64_t filled = own && !hasUse ? static_cast<int64_t>(own->Context().used) : 0;
    const std::string tokens = hasUse ? TokenText(use) : filled > 0 ? ShortCount(filled) + " tokens" : "";
    const std::string aboutTokens = hasUse ? "\n" + TokenTip(use) : filled > 0 ? "\nIts context has " + WholeCount(filled) + " tokens" : "";
    const int64_t context = tab.Lines().ContextOf(agent.tool), most = HandOverAt();
    const bool isLong = !own && most > 0 && context >= most;
    Tooltip((agent.name + (agent.kind.empty() || agent.kind == agent.name ? "" : "  (" + agent.kind + ")") + "\n" + doing + (still.empty() ? "" : "\nIt gave " + still) + aboutTokens + (isLong ? "\nIts context has " + ShortCount(context) + " tokens, and each step reads all of it again. It was asked to hand over to a new agent" : "") + click).c_str());
    if (ImGui::IsItemHovered() || isShown) draw->AddRectFilled({from.x - side, from.y}, {to.x + side, to.y}, isShown ? color::kSelection : color::kHover, Px(metric::kSmallCorner));
    const auto openOwn = [&] { app.chat.Show(app.chat.IndexOf(*own)); };
    if (isPressed && own) openOwn();
    else if (isPressed && place) place->workOwner = isShown ? std::nullopt : std::optional<std::string>(name), place->workIsAtEnd = true;
    else if (isPressed) m_agent = agent.tool, m_agentPlace = {}, m_page = Page::Agent;
    const float right = to.x - buttons - Px(metric::kGap), first = from.y + Px(2), second = first + Px(metric::kLine);
    // Its face, with a line that turns around it while it works.
    const ImVec2 face{from.x + Px(9), first + Px(metric::kLine) / 2};
    DrawFace(draw, face, Px(15), FaceOf(name), agent.isStopping || ended ? 0.4f : 1);
    if (!agent.isStopping && !ended) {
        const float turn = static_cast<float>(std::fmod(ImGui::GetTime() * 5, 2 * IM_PI));
        draw->PathArcTo(face, Px(10), turn, turn + 1.8f);
        draw->PathStroke(brand::kCyan, 0, Px(1.5f));
    }
    PushText(nullptr, metric::kSmallText);
    const float timeFrom = right - ImGui::CalcTextSize(time.c_str()).x;
    draw->AddText({timeFrom, first + ImFloor((Px(metric::kLine) - ImGui::GetFontSize()) / 2)}, color::kFaint, time.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, doing.starts_with("Waits") ? color::kGold : color::kMuted);
    const float tokensFrom = right - ImGui::CalcTextSize(tokens.c_str()).x, stillTo = tokens.empty() ? right : tokensFrom - Px(metric::kGap);
    const float stillFrom = stillTo - ImGui::CalcTextSize(still.c_str()).x, doingTo = still.empty() ? stillTo : stillFrom - Px(metric::kGap);
    ImGui::RenderTextEllipsis(draw, {from.x + text, second}, {doingTo, to.y}, doingTo, doing.c_str(), nullptr, nullptr);
    draw->AddText({stillFrom, second}, IsStillLong(agent) ? color::kGold : color::kFaint, still.c_str());
    draw->AddText({tokensFrom, second}, isLong ? color::kGold : color::kFaint, tokens.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::RenderTextEllipsis(draw, {from.x + text, first + ImFloor((Px(metric::kLine) - ImGui::GetFontSize()) / 2)}, {timeFrom - Px(metric::kMargin), second}, timeFrom - Px(metric::kMargin), agent.name.c_str(), nullptr, nullptr);
    ImGui::SetCursorScreenPos({to.x - buttons, from.y + ImFloor((height - stop) / 2)});
    if (place) {
        ImGui::BeginDisabled(!entry && !own);
        if (const bool sees = IconButton("conversation", icon::kMessageSquare, "See its conversation"); sees && own) openOwn();
        else if (sees) m_agent = agent.tool, m_agentPlace = {}, m_page = Page::Agent;
        ImGui::EndDisabled();
        if (hasStop) ImGui::SameLine(0, Px(2));
    }
    if (hasStop && IconButton("stop", icon::kSquare, "Stop this agent", false, !agent.isStopping)) own ? OwnAgents::StopHere(*own) : tab.StopTask(std::string(agent.task));
    ImGui::SetCursorScreenPos({from.x, to.y});
}

void AssistantView::DrawAgents(App& app, Conversation& tab, float width, float rows, Place* place) {
    const std::vector<RunningAgent>& agents = tab.Lines().Agents();
    const std::vector<const BackgroundTask*> tasks = tab.Lines().Background().Shown();
    const std::vector<const EndedAgent*> ended = EndedNow(tab);
    const std::vector<OwnRow> own = OwnAgents::RowsOf(app, tab, kEndedFor);
    if (agents.empty() && tasks.empty() && ended.empty() && own.empty()) return;
    const size_t running = agents.size() + static_cast<size_t>(std::ranges::count(own, false, &OwnRow::isOver));
    const Card card("##agents", width);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    PushText(nullptr, metric::kSmallText);
    std::string title = running == 0 ? "" : running == 1 ? "1 agent is working" : std::format("{} agents are working", running);
    if (const std::string behind = BackgroundText(tab.Lines().Background().Working()); !behind.empty()) title += (title.empty() ? "" : ", ") + behind;
    const ImVec2 head = ImGui::GetCursorScreenPos();
    Tinted(!title.empty() ? title.c_str() : tasks.empty() ? "Agents that ended" : "Ended in the background", color::kMuted);
    ImGui::PopFont();
    std::vector<std::string> canStop;
    for (const RunningAgent& agent : agents)
        if (agent.canStop && !agent.isStopping) canStop.push_back(agent.task);
    if (running - agents.size() > 1 || (tab.Provider() == AgentProvider::Claude && canStop.size() > 1)) { // above those of the rows, and the line stays as low as without it
        const ImVec2 below = ImGui::GetCursorScreenPos();
        const float button = Px(metric::kAction);
        ImGui::SetCursorScreenPos({head.x + ImGui::GetContentRegionAvail().x - button, head.y + ImFloor((below.y - head.y - button) / 2)});
        if (IconButton("stop-all", icon::kSquare, "Stop all agents")) {
            for (const std::string& task : canStop) tab.StopTask(task);
            for (const OwnRow& row : own) OwnAgents::StopHere(*row.chat);
        }
        ImGui::SetCursorScreenPos(below);
    }
    ImGui::Dummy({0, Px(metric::kGap)});
    // The rows go as far as the edge of the card at both sides, for the color under the mouse.
    const float side = Px(6), inner = ImGui::GetContentRegionAvail().x;
    const float shown = rows > 0 ? std::max(rows, Px(kAgentRow)) : static_cast<float>(std::min(agents.size() + tasks.size() + ended.size() + own.size(), kShownAgents)) * Px(kAgentRow);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() - side);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(side, 0));
    ImGui::BeginChild("##rows", {inner + 2 * side, shown}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();
    const float room = ImGui::GetContentRegionAvail().x;
    for (size_t i = 0; i < agents.size(); ++i) {
        ImGui::PushID(agents[i].task.c_str());
        DrawAgentRow(app, tab, agents[i], room, place);
        ImGui::PopID();
    }
    const auto drawOwn = [&](bool isOver) {
        for (const OwnRow& row : own) {
            if (row.isOver != isOver) continue;
            ImGui::PushID(row.shown.agent.task.c_str());
            DrawAgentRow(app, tab, row.shown.agent, room, place, isOver ? &row.shown : nullptr, row.chat);
            ImGui::PopID();
        }
    };
    drawOwn(false);
    for (const BackgroundTask* task : tasks) {
        ImGui::PushID(task->id.c_str());
        DrawTaskRow(tab, *task, room, Px(kAgentRow), place != nullptr);
        ImGui::PopID();
    }
    for (const EndedAgent* each : ended) {
        ImGui::PushID(each->agent.task.c_str());
        DrawAgentRow(app, tab, each->agent, room, place, each);
        ImGui::PopID();
    }
    drawOwn(true);
    ImGui::Dummy({0, 0});
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

bool AssistantView::IsWide(float width) { return width >= Px(kWideFrom); }

void AssistantView::DrawWorkFilter(Conversation& tab, Place& place, float width) {
    std::vector<ChatEntry>& entries = tab.Lines().Entries();
    const std::vector<std::string> names = AgentsIn(entries);
    if (place.workOwner && !place.workOwner->empty() && std::ranges::find(names, *place.workOwner) == names.end()) place.workOwner.reset(); // it was taken back
    // For the checks: what the work shows, with whose step each row is, and the faces.
    constexpr const char* kKinds[] = {"person", "text", "thinking", "tool", "local", "notice", "problem", "relayed"};
    std::string rows, faces = "\"main\":" + Quoted(MainFace().Code());
    for (const EntryRow& row : EntryView::RowsOf(entries, EntryShow::Work, place.workOwner)) {
        const ChatEntry& entry = *row.entry;
        const std::string what = entry.kind == Kind::Tool ? "tool " + entry.tool.name : std::string(kKinds[static_cast<int>(entry.kind)]) + " " + entry.text.substr(0, entry.text.find('\n'));
        rows += (rows.empty() ? "" : ",") + Quoted((row.agent ? AgentNameOf(row.agent->tool) : "main") + ": " + what);
    }
    for (const std::string& name : names) faces += "," + Quoted(name) + ":" + Quoted(FaceOf(name).Code());
    // An agent has its chip while it works. The one whose steps are read keeps it, so that they do not change under the eyes of the person.
    const std::vector<RunningAgent>& agents = tab.Lines().Agents();
    const auto isShown = [&](const std::string& name) { return place.workOwner == name || std::ranges::find(agents, name, &RunningAgent::name) != agents.end(); };
    std::vector<std::string>& chips = place.workChips;
    std::erase_if(chips, [&](const std::string& name) { return !isShown(name) || std::ranges::find(names, name) == names.end(); });
    for (const std::string& name : names)
        if (isShown(name) && std::ranges::find(chips, name) == chips.end()) chips.push_back(name);
    const bool hasRow = !chips.empty() || place.workOwner; // with only the steps of the conversation chosen, the way back to all stays
    std::string shown = hasRow ? R"("All","Main")" : "";
    for (const std::string& name : chips) shown += "," + Quoted(name);
    m_workState = ",\"agentWorkOwner\":" + (place.workOwner ? Quoted(place.workOwner->empty() ? "main" : *place.workOwner) : std::string("null")) + ",\"agentWorkRows\":[" + rows + "],\"agentFaces\":{" + faces + "},\"agentChips\":[" + shown + "]";
    if (!hasRow) return;
    // One chip for each: its face and its name.
    const float left = ImGui::GetCursorPosX();
    ImGui::Dummy({0, Px(metric::kGap)});
    ImGui::SetCursorPosX(left);
    const float height = Px(20), face = Px(14), pad = Px(6), gap = Px(4), end = ImGui::GetCursorScreenPos().x + width;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    PushText(nullptr, metric::kSmallText);
    const auto chip = [&](const std::string& label, const std::optional<std::string>& owner, const AgentFace* look, const std::string& tip, const std::string& more, bool isFirst) {
        const float textWidth = std::min(ImGui::CalcTextSize(label.c_str()).x, Px(110)), chipWidth = pad + (look ? face + Px(4) : 0) + textWidth + pad;
        if (!isFirst && ImGui::GetItemRectMax().x + gap + chipWidth <= end) ImGui::SameLine(0, gap);
        else if (!isFirst) ImGui::SetCursorPosX(left);
        const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + chipWidth, from.y + height};
        const bool isOn = place.workOwner == owner;
        ImGui::PushID(label.c_str());
        if (ImGui::InvisibleButton("##owner", {chipWidth, height})) place.workOwner = owner, place.workIsAtEnd = true;
        ImGui::PopID();
        NameItem(tip);
        Tooltip((tip + more).c_str());
        const bool isOver = ImGui::IsItemHovered();
        draw->AddRectFilled(from, to, isOn ? color::kSelection : isOver ? color::kHover : IM_COL32_BLACK_TRANS, Px(metric::kSmallCorner));
        if (isOn) draw->AddRect(from, to, color::kLine, Px(metric::kSmallCorner));
        float x = from.x + pad;
        if (look) DrawFace(draw, {x + face / 2, from.y + height / 2}, face, *look), x += face + Px(4);
        const float textTop = from.y + ImFloor((height - ImGui::GetFontSize()) / 2);
        ImGui::PushStyleColor(ImGuiCol_Text, isOn || isOver ? color::kText : color::kMuted);
        ImGui::RenderTextEllipsis(draw, {x, textTop}, {x + textWidth + 1, to.y}, x + textWidth + 1, label.c_str(), nullptr, nullptr);
        ImGui::PopStyleColor();
    };
    const AgentFace main = MainFace();
    chip("All", std::nullopt, nullptr, "Show the steps of all", "", true);
    chip("Main", std::string(), &main, "Show the steps of this conversation", "", false);
    for (const std::string& name : chips) {
        const AgentFace look = FaceOf(name);
        const auto running = std::ranges::find(agents, name, &RunningAgent::name);
        const std::string doing = running == agents.end() ? "It ended" : running->doing.empty() ? "Working" : running->doing;
        chip(name, name, &look, "Show the steps of " + name, "\n" + doing, false);
    }
    ImGui::PopFont();
    ImGui::Dummy({0, Px(metric::kGap)});
}

void AssistantView::DrawWork(App& app, Assistant& assistant, Place& place, float height) {
    Conversation& tab = assistant.Active();
    { // the filter stays over the steps while they scroll
        const float start = ImGui::GetCursorPosY(), room = ImGui::GetContentRegionAvail().x, width = std::min(room - 2 * Px(metric::kMargin), Px(kMostWide));
        const float x = ImGui::GetCursorPosX();
        ImGui::SetCursorPosX(x + ImFloor((room - width) / 2));
        DrawWorkFilter(tab, place, width);
        ImGui::SetCursorPosX(x);
        height = std::max(Px(60), height - (ImGui::GetCursorPosY() - start));
    }
    std::vector<ChatEntry>& entries = tab.Lines().Entries();
    const bool isEmpty = std::ranges::none_of(entries, [](const ChatEntry& entry) { return entry.kind == Kind::Tool || entry.kind == Kind::Thinking; });
    // The bar keeps its room also while there is nothing to scroll, so that the steps never change their width by themselves.
    const float room = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ScrollbarSize, width = std::min(room - 2 * Px(metric::kMargin), Px(kMostWide)), left = ImFloor((room - width) / 2), above = Px(metric::kGap), below = Px(20);
    EntryView view(app, place.workPage, m_pictures);
    view.show = EntryShow::Work;
    view.owner = place.workOwner;
    view.agents = &tab.Lines().Agents();
    // ImGui moves a window that scrolls in the frame after the one that asks for it. A result that came would push everything
    // for a frame, so the steps are measured first, and the window begins at its place with its whole height.
    const ImGuiWindow* window = place.workWindow ? ImGui::FindWindowByID(place.workWindow) : nullptr;
    const bool isOver = window && GImGui->HoveredWindow && ImGui::IsWindowChildOf(GImGui->HoveredWindow, const_cast<ImGuiWindow*>(window), false, false);
    const bool wentUp = isOver && ImGui::GetIO().MouseWheel > 0, isDragging = place.workBar && ImGui::GetActiveID() == place.workBar;
    if (wentUp || isDragging) place.workIsAtEnd = false;
    if (!isEmpty) {
        const float scroll = !window ? 0 : window->ScrollTarget.y < FLT_MAX ? window->ScrollTarget.y : window->Scroll.y; // the wheel of this frame waits in the target
        const EntryView::Heights heights = view.Measure(entries, width, tab.IsWorking(), scroll - above, scroll - above + height);
        if (heights.isFolded) place.workIsAtEnd = false; // the person reads what was opened
        ImGui::SetNextWindowContentSize({0, ImFloor(above + heights.all + below)});
        if (place.workIsAtEnd) ImGui::SetNextWindowScroll({-1, above + heights.all + below}); // as far as it goes
        else if (heights.above != 0 && !heights.isFolded) ImGui::SetNextWindowScroll({-1, std::max(0.0f, scroll + heights.above)});
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##work", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    place.workWindow = ImGui::GetCurrentWindow()->ID, place.workBar = ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
    if (!wentUp && !isDragging && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - Px(4)) place.workIsAtEnd = true;
    place.workPage.Begin();
    ImGui::SetCursorPos({left, above});
    if (isEmpty) {
        Wrapped(tab.IsWorking() ? "The agent is starting." : "What the agent does for your messages shows here: the tools it uses and what it thinks.", color::kFaint, metric::kSmallText);
        ImGui::SetCursorPosX(left);
    }
    const float top = ImGui::GetCursorPosY();
    const EntryAction action = view.Draw(entries, width, tab.IsWorking());
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + below);
    ImGui::Dummy({0, 0});
    const WorkFrame now{ImGui::GetFrameCount(), static_cast<int>(ImGui::GetItemRectMax().y - ImGui::GetCurrentWindow()->InnerRect.Max.y), view.firstSeen, static_cast<int>(view.firstTop)};
    if (m_workFrames.empty() || std::tie(m_workFrames.back().below, m_workFrames.back().first, m_workFrames.back().top) != std::tie(now.below, now.first, now.top)) m_workFrames.push_back(now);
    if (m_workFrames.size() > kKeptFrames) m_workFrames.erase(m_workFrames.begin());
    place.workPage.End();
    if (place.workGoal) {
        if (place.workOwner && !place.workOwner->empty()) place.workOwner.reset(); // the turn is among the steps of the conversation
        ImGui::SetScrollY(top + EntryView::TopOf(entries, *std::exchange(place.workGoal, {}), EntryShow::Work, place.workOwner)), place.workIsAtEnd = false;
    }
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("##copy-work");
    if (BeginMenuPopup("##copy-work")) {
        if (MenuEntry("Copy", icon::kCopy, "Ctrl+C", false, place.workPage.HasSelection())) place.workPage.Copy();
        if (MenuEntry("Select all")) place.workPage.SelectAll();
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    Do(app, assistant, action);
}

void AssistantView::DrawWorkColumn(App& app, Assistant& assistant, Place& place) {
    Conversation& tab = assistant.Active();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::BeginChild("##work-column", {0, 0}, 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::GetWindowDrawList()->AddLine(from, {from.x, from.y + ImGui::GetWindowHeight()}, color::kEdge);
    const float side = Px(metric::kMargin), width = ImGui::GetContentRegionAvail().x - 2 * side;
    ImGui::SetCursorPos({side, Px(metric::kGap)});
    PushText(GetFonts().bold, metric::kSmallText);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Work");
    ImGui::PopFont();
    if (tab.IsWorking()) {
        ImGui::SameLine(0, Px(metric::kMargin));
        PushText(nullptr, metric::kSmallText);
        ImGui::AlignTextToFramePadding();
        Tinted(TimeText(tab.WorkingSeconds()).c_str(), color::kFaint);
        ImGui::PopFont();
    }
    if (const TokenUse use = tab.Lines().TokensOf(""); use.input + use.output + use.cache > 0) {
        ImGui::SameLine(0, Px(metric::kMargin));
        PushText(nullptr, metric::kSmallText);
        ImGui::AlignTextToFramePadding();
        Tinted(TokenText(use).c_str(), color::kFaint);
        NameItem("Tokens of the conversation");
        Tooltip(("This conversation, without its agents\n" + TokenTip(use)).c_str());
        ImGui::PopFont();
    }
    ImGui::SameLine(side + width - Px(metric::kAction));
    if (IconButton("hide-work", icon::kX, "Hide the work")) m_hidesWork = true, m_readsWork = false;
    ImGui::PushID(&tab);
    // The agents above and the steps of this conversation below, with a line between them that moves.
    const float split = Px(6), rest = ImGui::GetContentRegionAvail().y - split;
    ImGui::SetCursorPosX(side);
    if (tab.Lines().Agents().empty() && tab.Lines().Background().Shown().empty() && EndedNow(tab).empty() && OwnAgents::RowsOf(app, tab, kEndedFor).empty()) {
        PushText(nullptr, metric::kSmallText);
        Tinted("No agent is working", color::kFaint);
        ImGui::PopFont();
    } else {
        const float card = ImFloor(rest * m_agentsShare), inner = card - ImGui::GetTextLineHeight() - Px(metric::kGap + 2 * metric::kMargin + 2);
        ImGui::BeginChild("##agents-part", {width, card}, 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        DrawAgents(app, tab, width, inner, &place);
        ImGui::EndChild();
        const ImVec2 line = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##split", {width, split});
        NameItem("Line between the agents and the steps");
        const bool isMoving = ImGui::IsItemActive();
        if (isMoving && rest > 0) m_agentsShare = std::clamp(m_agentsShare + ImGui::GetIO().MouseDelta.y / rest, 0.15f, 0.85f);
        if (isMoving || ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        ImGui::GetWindowDrawList()->AddLine({line.x, line.y + split / 2}, {line.x + width, line.y + split / 2}, isMoving || ImGui::IsItemHovered() ? color::kBlue : color::kEdge);
    }
    ImGui::SetCursorPosX(side);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(6), Px(6)));
    ImGui::BeginGroup();
    DrawTodos(tab, place, width);
    ImGui::EndGroup();
    ImGui::PopStyleVar();
    DrawWork(app, assistant, place, ImGui::GetContentRegionAvail().y);
    ImGui::PopID();
    ImGui::EndChild();
}

} // namespace next
