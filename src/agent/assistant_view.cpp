#include "agent/assistant_view.h"
#include "agent/assistant.h"
#include "agent/own_agents.h"
#include "agent/relay.h"
#include "agent/tool_look.h"
#include "agent/view_parts.h"
#include "app/app.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <ranges>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

constexpr float kTab = 28;
constexpr const char* kSite = "https://claude.com/claude-code";
constexpr const char* kWords[] = {"Working", "Thinking it over", "Looking around", "Putting it together", "Weighing it", "Sketching", "Tinkering", "Following the thread"};

void Spinner(ImVec2 center, float radius, ImU32 tint) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float turn = static_cast<float>(std::fmod(ImGui::GetTime() * 5, 2 * IM_PI));
    draw->AddCircle(center, radius, color::kLine, 0, Px(1.5f));
    draw->PathArcTo(center, radius, turn, turn + 1.8f);
    draw->PathStroke(tint, 0, Px(1.5f));
}

std::string TitleOf(const Conversation& tab) { return !tab.Title().empty() ? tab.Title() : tab.IsReading() ? "Opening..." : "New conversation"; }

void GiveName(Assistant& assistant, Conversation& tab, const std::string& name) {
    if (tab.Session().empty()) tab.Rename(name);
    else assistant.Rename(tab.Session(), name);
}

std::string TokensText(double tokens) { return tokens >= 1e6 ? std::format("{:.1f}M", tokens / 1e6) : tokens >= 1000 ? std::format("{:.0f}k", tokens / 1000) : std::format("{:.0f}", tokens); }

/// The text as a quote of Markdown, with room for what the person writes about it.
std::string QuoteOf(const std::string& text) {
    std::string quote = "> ";
    for (const char letter : text.substr(0, text.find_last_not_of('\n') + 1)) quote += letter == '\n' ? std::string("\n> ") : std::string(1, letter);
    return quote + "\n\n";
}

/// How the conversation is named by `claude --resume`.
void CopyId(App& app, const Conversation& tab) {
    ImGui::SetClipboardText(tab.Session().c_str());
    app.Notify(LogLevel::Info, "Agent", "The id is in the clipboard. In a terminal, claude --resume takes it");
}

std::string LastAnswer(const Conversation& tab) {
    const std::vector<ChatEntry>& entries = tab.Lines().Entries();
    const auto last = std::ranges::find_if(entries.rbegin(), entries.rend(), [](const ChatEntry& entry) { return entry.kind == Kind::Text; });
    return last == entries.rend() ? "" : last->text;
}

} // namespace

std::string ConversationText(const Conversation& tab) {
    std::string text = "# " + TitleOf(tab) + "\n";
    for (const ChatEntry& entry : tab.Lines().Entries()) {
        if (entry.kind == Kind::Person) text += "\n## You\n\n" + entry.text + "\n";
        if (entry.kind == Kind::Text || entry.kind == Kind::Local) text += "\n" + entry.text + "\n";
        if (entry.kind == Kind::Tool && !entry.drawn.look.name.empty()) text += "\n- **" + entry.drawn.look.name + "** " + entry.drawn.look.what + "\n";
        if (entry.kind == Kind::Notice || entry.kind == Kind::Problem) text += "\n> " + entry.text + "\n";
    }
    return text;
}

// ─── The top ────────────────────────────────────────────────────────────────

void AssistantView::DrawRename(Assistant& assistant) {
    Conversation& tab = assistant.Active();
    if (std::exchange(m_opensRename, false)) m_name = tab.Title(), ImGui::OpenPopup("##rename");
    if (!ImGui::BeginPopup("##rename")) return;
    const FieldRow field;
    ImGui::SetNextItemWidth(Px(260));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (ImGui::InputTextWithHint("##name", "Name of the conversation", &m_name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll) && !m_name.empty()) {
        GiveName(assistant, tab, m_name);
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void AssistantView::DrawMenu(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    if (MenuEntry("Rename...", icon::kPencil, nullptr, false, !tab.IsNew())) Do(app, assistant, Composer::Asked{ChatCommand::Rename, ""});
    if (MenuEntry("Fork", icon::kGitBranch, nullptr, false, !tab.IsNew())) Do(app, assistant, Composer::Asked{ChatCommand::Fork, ""});
    if (MenuEntry("Rewind...", icon::kUndo2, nullptr, false, !tab.IsNew() && !tab.IsWorking())) Do(app, assistant, Composer::Asked{ChatCommand::Rewind, ""});
    if (MenuEntry("Copy all as Markdown", icon::kCopy, nullptr, false, !tab.IsNew())) Do(app, assistant, Composer::Asked{ChatCommand::Export, ""});
    if (MenuEntry("Copy the id", icon::kCopy, nullptr, false, !tab.Session().empty())) CopyId(app, tab);
    if (MenuEntry("Open the last closed one", icon::kHistory, "Ctrl+Shift+T", false, assistant.CanReopen())) assistant.Reopen();
    if (!tab.IsNew()) {
        const auto installed = assistant.shared.InstalledProviders();
        if (installed.size() > 1) {
            ImGui::SeparatorText("Hand off to");
            for (const ProviderSpec* spec : installed) {
                if (spec->id == tab.ProviderId()) continue;
                if (MenuEntry(spec->name.c_str(), icon::kRepeat)) assistant.HandOff(tab.Lines().Entries().size(), spec->id);
            }
        }
    }
    ImGui::Separator();
    if (MenuEntry("Accounts and limits", icon::kUsers)) OpenPage(app, assistant, Page::Accounts);
    if (MenuEntry("MCP servers", icon::kPlug)) OpenPage(app, assistant, Page::Servers);
    if (MenuEntry("Memory of the model", icon::kGauge)) OpenPage(app, assistant, Page::Context);
    if (MenuEntry("Spending", icon::kActivity)) OpenPage(app, assistant, Page::Spending);
    if (app.supervisor.steps.HasList() && MenuEntry("Steps", icon::kListTodo)) OpenPage(app, assistant, Page::Steps);
    ImGui::Separator();
    const bool isFocused = GetSettings().On("agent.focus-view");
    if (MenuEntry("Focus view", isFocused ? icon::kCheck : icon::kEye, "Ctrl+Alt+F")) Do(app, assistant, Composer::Asked{ChatCommand::FocusView, ""});
    if (MenuEntry("Settings", icon::kSettings)) Do(app, assistant, Composer::Asked{ChatCommand::Settings, ""});
}

// ─── The messages ───────────────────────────────────────────────────────────

void AssistantView::DrawWelcome(const App& app, Assistant& assistant, float width) {
    const float left = ImGui::GetCursorPosX();
    ImGui::Dummy({0, Px(24)});
    ImGui::SetCursorPosX(left);
    ImGui::BeginChild("##welcome", {width, 0}, ImGuiChildFlags_AutoResizeY);
    if (!assistant.HasProgram()) {
        Wrapped("No supported agent CLI (Claude Code, Antigravity, OpenCode, Gemini, Kimi, or Codex) was found on this computer.", color::kGold);
        ImGui::Spacing();
        Wrapped("Install an agent CLI or configure a custom ACP agent in Settings > Agent, then look again.", color::kText);
        ImGui::TextLinkOpenURL("claude.com/claude-code", kSite);
        ImGui::Spacing();
        if (TextButton(icon::kRefreshCw, "Look again")) assistant.FindProgram();
        ImGui::EndChild();
        return;
    }
    PushText(GetFonts().bold, metric::kHeading);
    ImGui::TextWrapped("What do we make?");
    ImGui::PopFont();
    ImGui::Dummy({0, Px(metric::kGap)});
    Wrapped(app.HasFolder() ? "The agent reads and changes the files of this folder, runs commands and sees what is open in the editor."
                            : "No folder is open, so the agent works in your own folder of this computer. Open one to work on a project.", color::kMuted);
    ImGui::Dummy({0, Px(metric::kMargin)});
    constexpr const char* kIdeas[] = {"Explain how this project is organized", "Run the tests and fix what fails", "Look for bugs in the file that is open"};
    for (const char* idea : kIdeas | std::views::take(app.HasFolder() ? std::ssize(kIdeas) : 0)) {
        ImGui::PushID(idea);
        const float wrap = ImGui::GetContentRegionAvail().x - Px(20), height = ImGui::CalcTextSize(idea, nullptr, false, wrap).y + Px(14);
        const ImVec2 from = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##idea", {wrap + Px(20), height})) assistant.Active().draft.text = idea, assistant.wantsFocus = true;
        NameItem(idea);
        const bool isOver = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(from, {from.x + wrap + Px(20), from.y + height}, isOver ? color::kHover : color::kSurface, Px(metric::kCorner));
        draw->AddText(nullptr, 0, {from.x + Px(10), from.y + Px(7)}, isOver ? color::kText : color::kMuted, idea, nullptr, wrap);
        ImGui::PopID();
    }
    ImGui::Dummy({0, Px(metric::kMargin)});
    const Conversation& tab = assistant.Active();
    Wrapped(tab.ProviderId() != "claude" ? "What you write, and what the agent reads to answer, goes to the company of " + tab.ProviderName() + " with your account. Nothing goes before the first message."
            : tab.HasOtherModel() && tab.GoesOnWith().service == kRouterAccount
                ? "What you write, and what the model reads to answer, goes by your router to the company of the model, with your plan there. Nothing goes before the first message."
            : tab.HasOtherModel()
                ? "What you write, and what the model reads to answer, goes to OpenRouter and to the company that runs the model. Nothing goes before the first message."
                : "What you write, and what Claude reads to answer, goes to Anthropic with your account. Nothing goes before the first message.", color::kFaint, metric::kSmallText);
    ImGui::EndChild();
}

void AssistantView::DrawWorking(const Conversation& tab, float left) {
    ImGui::SetCursorPosX(left);
    ImGui::Dummy({0, Px(6)});
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float line = ReadingLine();
    Spinner({from.x + left - ImGui::GetCursorPosX() + Px(12.5f), from.y + line / 2}, Px(5), brand::kCyan);
    const double seconds = tab.WorkingSeconds();
    const std::string status = tab.IsAwaited() ? "Waiting for Claude Code, which went on without this window" : tab.IsStopping() ? "Stopping" : tab.Status() == "compacting" ? "Making the memory smaller" : kWords[static_cast<size_t>(seconds / 12) % std::size(kWords)];
    ImGui::SetCursorPosX(left + Px(30));
    ImGui::AlignTextToFramePadding();
    Tinted((status + "...").c_str(), brand::kCyan);
    ImGui::SameLine(0, Px(metric::kMargin));
    Tinted((TimeText(seconds) + (!GetSettings().On("agent.escape-stops") ? "" : tab.IsAwaited() ? "   Esc ends its work" : "   Esc to stop")).c_str(), color::kFaint);
}

void AssistantView::DrawJump(Place& place, ImVec2 from, ImVec2 to) {
    if (place.isAtEnd) return;
    const float size = Px(28);
    const ImVec2 corner{(from.x + to.x - size) / 2, to.y - size - Px(metric::kMargin)}, back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(corner);
    ImGui::BeginChild("##jump", {size, size}, 0, ImGuiWindowFlags_NoBackground);
    if (ImGui::InvisibleButton("##down", {size, size})) place.isAtEnd = true;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 center{corner.x + size / 2, corner.y + size / 2};
    draw->AddCircleFilled(center, size / 2 - 1, ImGui::IsItemHovered() ? color::kSelection : color::kSurface);
    draw->AddCircle(center, size / 2 - 1, color::kLine);
    draw->AddText({center.x - ImGui::CalcTextSize(icon::kArrowDown).x / 2, center.y - ImGui::GetFontSize() / 2}, color::kText, icon::kArrowDown);
    Tooltip("To the end");
    ImGui::EndChild();
    ImGui::SetCursorScreenPos(back);
}

void AssistantView::DrawPinned(Place& place, const std::vector<ChatEntry>& entries, float left, float width, float top) {
    if (!GetSettings().On("agent.pin-message")) return;
    std::optional<size_t> last;
    float end = top - ImGui::GetScrollY();
    for (size_t i = 0; i < entries.size() && end <= 0; ++i) {
        end += EntryView::HeightOf(entries[i], EntryShow::Chat);
        if (entries[i].kind == Kind::Person && end <= 0) last = i;
    }
    if (!last || entries[*last].text.empty()) return;
    const ImVec2 corner = ImGui::GetWindowPos(), from{corner.x + left, corner.y + Px(metric::kGap)}, to{from.x + width, from.y + Px(kTab)};
    ImGui::SetCursorScreenPos(from);
    ImGui::BeginChild("##pinned", {width, Px(kTab)}, 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    if (ImGui::InvisibleButton("##message", {width, Px(kTab)})) place.goal = last;
    NameItem("Your message");
    Tooltip("Your message. Click to go to it");
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, to, ImGui::IsItemHovered() ? color::kSelection : color::kSurface, Px(metric::kCorner));
    draw->AddRect(from, to, color::kLine, Px(metric::kCorner));
    const std::string& text = entries[*last].text;
    ImGui::RenderTextEllipsis(draw, {from.x + Px(metric::kMargin), from.y + ImFloor((Px(kTab) - ImGui::GetFontSize()) / 2)}, to, to.x - Px(metric::kMargin), text.substr(0, text.find('\n')).c_str(), nullptr, nullptr);
    ImGui::EndChild();
}

void AssistantView::DrawMessages(App& app, Assistant& assistant, Place& place, float height) {
    Conversation& tab = assistant.Active();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float whole = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##messages", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const float room = ImGui::GetContentRegionAvail().x, width = std::min(room - 2 * Px(kSide), Px(kMostWide)), left = ImFloor((room - width) / 2);
    const bool wentUp = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::GetIO().MouseWheel > 0, isDragging = ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
    if (wentUp || isDragging) place.isAtEnd = false;
    if (!wentUp && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - Px(4)) place.isAtEnd = true;
    if (std::exchange(assistant.showsEnd, false)) place.isAtEnd = true;
    place.page.Begin();
    ImGui::SetCursorPos({left, Px(metric::kMargin)});
    std::vector<ChatEntry>& entries = tab.Lines().Entries();
    if (tab.IsReading() || (tab.IsLoading() && entries.empty())) Muted("Reading the conversation...");
    else if (entries.empty()) DrawWelcome(app, assistant, width);
    if (tab.IsCut() && !tab.IsReading()) {
        ImGui::SetCursorPosX(left);
        if (TextButton(icon::kHistory, "Show the messages from before")) tab.ReadAll(), place.isAtEnd = false;
    }
    ImGui::SetCursorPosX(left);
    const float top = ImGui::GetCursorPosY();
    EntryView view(app, place.page, m_pictures);
    view.show = EntryShow::Chat;
    const EntryAction action = view.Draw(entries, width, tab.IsWorking());
    if ((tab.IsWorking() || tab.IsAwaited()) && tab.Questions().empty()) DrawWorking(tab, left);
    ImGui::Dummy({0, Px(20)});
    place.page.End();
    if (const std::string text = place.page.TakeQuote(); !text.empty()) {
        std::string& draft = tab.draft.text;
        if (place.asksAside) draft = "/btw " + QuoteOf(text) + draft;
        else draft += (draft.empty() || draft.ends_with('\n') ? "" : "\n") + QuoteOf(text);
        assistant.wantsFocus = true;
    }
    if (place.goal) ImGui::SetScrollY(top + EntryView::TopOf(entries, *std::exchange(place.goal, {}), EntryShow::Chat)), place.isAtEnd = false;
    else if (place.isAtEnd) ImGui::SetScrollHereY(1);
    DrawPinned(place, entries, left, width, top);
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("##copy");
    if (BeginMenuPopup("##copy")) {
        if (MenuEntry("Copy", icon::kCopy, "Ctrl+C", false, place.page.HasSelection())) place.page.Copy();
        if (MenuEntry("Write about it", icon::kMessageSquare, nullptr, false, place.page.HasSelection())) place.asksAside = false, place.page.Quote();
        if (MenuEntry("Ask beside the conversation", icon::kCornerDownRight, nullptr, false, place.page.HasSelection())) place.asksAside = true, place.page.Quote();
        if (MenuEntry("Select all")) place.page.SelectAll();
        if (MenuEntry("Copy the last answer", "", nullptr, false, !LastAnswer(tab).empty())) ImGui::SetClipboardText(LastAnswer(tab).c_str());
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    DrawJump(place, from, {from.x + whole, from.y + height});
    Do(app, assistant, action);
}

// ─── Under the messages ─────────────────────────────────────────────────────

void AssistantView::DrawBottom(App& app, Assistant& assistant, Place& place) {
    Conversation& tab = assistant.Active();
    const float room = ImGui::GetContentRegionAvail().x, width = std::min(room - 2 * Px(kSide - 4), Px(kMostWide)), left = ImFloor((room - width) / 2), top = ImGui::GetCursorPosY();
    ImGui::SetCursorPosX(left);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(6), Px(6)));
    ImGui::BeginChild("##bottom", {width, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const Account& used = tab.GoesOnWith();
    if (tab.WillLeave()) {
        const Card card("##leaving", width);
        Wrapped("This one goes on with " + used.name + " when the answer and its agents end.", color::kMuted, metric::kSmallText);
        if (TextButton(icon::kRefreshCw, "Change now")) tab.FollowAccount(app, true);
        Tooltip("Ends the answer here. The other account goes on from there, and takes up its agents again");
    }
    if (!m_hasColumn) DrawTodos(tab, place, width), DrawAgents(app, tab, width);
    const bool isAsked = !tab.Questions().empty();
    const std::vector<Conversation*> asking = isAsked ? std::vector<Conversation*>() : OwnAgents::AskingOf(app, tab);
    const bool isClaude = tab.Provider() == AgentProvider::Claude;
    if (!isAsked) {
        if (!tab.Queue().empty()) {
            const auto& queue = tab.Queue();
            const Card card("##queue", width);
            PushText(GetFonts().bold, metric::kTinyText);
            Tinted(std::format("{} in queue{}", queue.size(), !tab.WaitsForModel() ? "" : tab.HasOtherModel() ? ". Waits for the way to the model and goes by itself" : ". Looks how much of the week is used and goes by itself").c_str(), color::kMuted);
            ImGui::PopFont();
            std::string removeId, editId, sendNowId;
            for (size_t i = 0; i < queue.size(); ++i) {
                const auto& queued = queue[i];
                ImGui::PushID(queued.id.c_str());
                const bool isOfPerson = !queued.draft.IsEmpty() || queued.relayed.empty();
                std::string preview = isOfPerson ? queued.draft.text : "From " + queued.relayed.front().first + ": " + SentText(queued.relayed.front().second);
                if (!isOfPerson && queued.relayed.size() > 1) preview = std::format("{} messages. {}", queued.relayed.size(), preview);
                std::ranges::replace(preview, '\n', ' ');
                std::ranges::replace(preview, '\r', ' ');
                if (preview.empty()) preview = "(attachment)";
                const float controls = Px(78);
                ImGui::AlignTextToFramePadding();
                ClippedText(std::format("#{}  {}", i + 1, preview).c_str(), std::max(Px(40), ImGui::GetContentRegionAvail().x - controls), color::kText);
                NameItem(preview);
                ImGui::SameLine();
                AlignRight(controls);
                ImGui::BeginDisabled(!isOfPerson); // the words of another window are not for the box of the person
                if (IconButton("edit", icon::kPencil, "Edit queued message")) editId = queued.id;
                ImGui::EndDisabled();
                ImGui::SameLine(0, Px(2));
                if (IconButton("now", icon::kArrowUp, isClaude ? "Send this now. Its agents go on" : "Stop current turn and send this now")) sendNowId = queued.id;
                ImGui::SameLine(0, Px(2));
                if (IconButton("drop", icon::kX, "Remove from queue")) removeId = queued.id;
                ImGui::PopID();
            }
            if (!editId.empty()) tab.EditQueued(editId), assistant.wantsFocus = true;
            else if (!sendNowId.empty()) tab.SendQueuedNow(app, sendNowId);
            else if (!removeId.empty()) tab.RemoveQueued(removeId);
        }
        if (tab.StandsStill()) DrawStuckCard(tab);
        if (assistant.HasProgram() && assistant.MustAskTrust(tab)) DrawTrustCard(assistant);
        else if ((tab.IsBlocked() || tab.IsAtCeiling()) && tab.CanContinue()) DrawLimitCard(app, assistant);
        else if (isClaude && !assistant.shared.program.empty() && (used.state == Account::State::Out || used.isLoggingIn)) DrawLoginCard(assistant);
        else if (tab.ProviderId() == "antigravity" && !assistant.shared.agyProgram.empty() && assistant.shared.agyNeedsLogin) DrawLoginCard(assistant);
        else if (tab.CanContinue()) DrawAgainCard(app, tab);
        if (!asking.empty()) {
            Conversation& agent = *asking.front();
            size_t all = 0;
            for (const Conversation* each : asking) all += each->Questions().size();
            const size_t before = agent.Questions().size();
            m_question.Draw(app, agent, width, false, all - 1);
            if (agent.Questions().size() < before) assistant.wantsFocus = true; // the press took the keyboard from the message
        }
        Do(app, assistant, m_composer.Draw(app, assistant, m_pictures, width));
    }
    if (asking.empty()) m_question.Draw(app, tab, width, m_hasKeys);
    if (isAsked && tab.Questions().empty() && m_hasKeys) assistant.wantsFocus = true; // the box of the message comes back, for the next one
    ImGui::Dummy({0, Px(6)});
    ImGui::EndChild();
    ImGui::PopStyleVar();
    m_bottom = ImGui::GetCursorPosY() - top;
}

void AssistantView::DrawChat(App& app, Assistant& assistant) {
    Place& place = m_places[&assistant.Active()];
    HandleKeys(app, assistant, place);
    // The chat in the middle, and what Claude does in a column at its right when there is room for both.
    const float whole = ImGui::GetContentRegionAvail().x;
    m_hasColumn = IsWide(whole) && !m_hidesWork;
    const float column = m_hasColumn ? std::clamp(ImFloor(whole * kWorkShare), Px(kNarrowestWork), Px(kWidestWork)) : 0;
    const ImVec2 corner = ImGui::GetCursorPos();
    ImGui::BeginChild("##chat", {whole - column, 0}, 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const float height = std::max(Px(60), ImGui::GetContentRegionAvail().y - m_bottom - Px(metric::kGap));
    ImGui::PushID(&assistant.Active());
    if (!m_hasColumn && m_readsWork) DrawWork(app, assistant, place, height);
    else DrawMessages(app, assistant, place, height);
    ImGui::PopID();
    DrawBottom(app, assistant, m_places[&assistant.Active()]); // a fork made another conversation the active one
    ImGui::EndChild();
    if (!m_hasColumn) return;
    ImGui::SetCursorPos({corner.x + whole - column, corner.y});
    DrawWorkColumn(app, assistant, m_places[&assistant.Active()]);
}

// ─── The other pages ────────────────────────────────────────────────────────

void AssistantView::DrawPageTitle(const char* title) {
    ImGui::SetCursorPos({ImGui::GetCursorPosX() + Px(metric::kMargin), ImGui::GetCursorPosY() + Px((metric::kPanelTitle - metric::kAction) / 2 - 1)});
    if (IconButton("back", icon::kArrowLeft, "Back to the conversation  (Esc)")) m_page = Page::Chat;
    ImGui::SameLine(0, Px(6));
    PushText(GetFonts().bold, metric::kSmallText);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + ImFloor((Px(metric::kAction) - ImGui::GetFontSize()) / 2));
    ClippedText(title, ImGui::GetContentRegionAvail().x - Px(metric::kAction + 2 * metric::kMargin), color::kText); // a page can have a button at the right
    ImGui::PopFont();
    if (m_hasKeys && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape)) m_page = Page::Chat;
}

void AssistantView::DrawContext(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    const ContextUse& context = tab.Context();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##context", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    if (context.most <= 0) {
        Wrapped("Shown after the first answer.", color::kMuted);
    } else {
        Wrapped(std::format("{} of {} tokens, {:.0f}%", TokensText(context.used), TokensText(context.most), context.Share() * 100), color::kText);
        const float width = ImGui::GetContentRegionAvail().x;
        const ImVec2 from = ImGui::GetCursorScreenPos();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(from, {from.x + width, from.y + Px(8)}, color::kLine, Px(3));
        draw->AddRectFilled(from, {from.x + width * static_cast<float>(std::min(context.Share(), 1.0)), from.y + Px(8)}, context.Share() > 0.85 ? color::kGold : color::kBlue, Px(3));
        ImGui::Dummy({0, Px(14)});
        for (const auto& [name, tokens] : context.parts) {
            Tinted(name.c_str(), color::kMuted);
            ImGui::SameLine(width * 0.7f);
            Tinted(TokensText(tokens).c_str(), color::kText);
        }
    }
    ImGui::Spacing();
    Wrapped("When it is full, the agent makes a summary of what was said and goes on with it. You can ask for that now.", color::kFaint, metric::kSmallText);
    ImGui::BeginDisabled(tab.IsWorking() || tab.IsNew());
    if (TextButton(icon::kLayers, "Make a summary now")) tab.Say(app, {"/compact", {}, ""}), m_page = Page::Chat;
    ImGui::EndDisabled();
    ImGui::EndChild();
}

void AssistantView::DrawRewind(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##rewind", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    Wrapped("Choose the message to go back to. Files are those that the agent changed with its own tools.", color::kMuted, metric::kSmallText);
    EntryAction action;
    const std::vector<ChatEntry>& entries = tab.Lines().Entries();
    for (size_t i = entries.size(); i-- > 0;) {
        if (entries[i].kind != Kind::Person) continue;
        const Card card(std::format("##message{}", i).c_str(), ImGui::GetContentRegionAvail().x);
        ClippedText(entries[i].text.substr(0, entries[i].text.find('\n')).c_str(), ImGui::GetContentRegionAvail().x, color::kText);
        if (TextButton(icon::kMessageSquare, "Conversation")) action = {EntryAction::Kind::Rewind, "", i};
        ImGui::SameLine();
        if (TextButton(icon::kFiles, "Files")) action = {EntryAction::Kind::RewindFiles, "", i};
        ImGui::SameLine();
        if (TextButton(icon::kHistory, "Both")) action = {EntryAction::Kind::RewindBoth, "", i};
    }
    ImGui::EndChild();
    if (action.kind != EntryAction::Kind::None) m_page = Page::Chat;
    Do(app, assistant, action);
}

// ─── What the person asks ───────────────────────────────────────────────────

void AssistantView::DrawAgent(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    ChatEntry* entry = tab.Lines().FindTool(m_agent);
    if (!entry) return void(m_page = Page::Chat);
    const std::vector<RunningAgent>& agents = tab.Lines().Agents();
    const auto agent = std::ranges::find(agents, m_agent, &RunningAgent::tool);
    const bool isRunning = agent != agents.end();
    const std::string given = TextOf(entry->tool.input, "name"), name = given.empty() ? TextOf(entry->tool.input, "description") : given;
    const std::string state = isRunning ? TimeText(static_cast<double>(std::max<int64_t>(0, Now() - agent->started))) + "   " + DoingOf(app, *agent, entry) : "It ended";
    const float side = Px(kSide), whole = ImGui::GetContentRegionAvail().x;
    const ImVec2 button{whole - Px(metric::kAction) - Px(metric::kMargin), ImGui::GetCursorPosY() + Px((metric::kPanelTitle - metric::kAction) / 2 - 1)};
    DrawPageTitle(name.empty() ? "Agent" : name.c_str());
    if (isRunning && agent->canStop) {
        const ImVec2 back = ImGui::GetCursorPos();
        ImGui::SetCursorPos(button);
        if (IconButton("stop", icon::kSquare, "Stop this agent", false, !agent->isStopping)) tab.StopTask(std::string(agent->task));
        ImGui::SetCursorPos(back);
    }
    ImGui::SetCursorPosX(side);
    PushText(nullptr, metric::kSmallText);
    ClippedText(state.c_str(), whole - 2 * side, color::kMuted);
    ImGui::PopFont();
    Place& place = m_agentPlace;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("##agent", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const float room = ImGui::GetContentRegionAvail().x, width = std::min(room - 2 * side, Px(kMostWide)), left = ImFloor((room - width) / 2);
    const bool wentUp = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::GetIO().MouseWheel > 0, isDragging = ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y);
    if (wentUp || isDragging) place.isAtEnd = false;
    if (!wentUp && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - Px(4)) place.isAtEnd = true;
    place.page.Begin();
    ImGui::SetCursorPos({left, Px(metric::kMargin)});
    EntryView view(app, place.page, m_pictures);
    view.canGoBack = false;
    const EntryAction action = view.Draw(entry->tool.steps, width, isRunning);
    m_agentLines.clear();
    for (const ChatEntry& step : entry->tool.steps)
        m_agentLines += (m_agentLines.empty() ? "" : ",") + Quoted(step.kind == Kind::Tool ? "tool: " + step.tool.name : (step.kind == Kind::Person ? "person: " : "text: ") + step.text);
    ImGui::Dummy({0, Px(20)});
    place.page.End();
    if (place.isAtEnd) ImGui::SetScrollHereY(1);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) && place.page.HasSelection()) place.page.Copy();
    ImGui::EndChild();
    Do(app, assistant, action);
}

void AssistantView::OpenPage(App& app, Assistant& assistant, Page page) {
    m_page = page;
    if (page == Page::Accounts) m_accounts.Open(assistant);
    if (page == Page::Spending) m_spending.Open(assistant);
    if (page == Page::Servers) m_servers.Open(app, assistant);
}

void AssistantView::Do(App& app, Assistant& assistant, const Composer::Asked& asked) {
    Conversation& tab = assistant.Active();
    switch (asked.command) {
    case ChatCommand::Clear: assistant.New(), assistant.wantsFocus = true, m_page = Page::Chat; break;
    case ChatCommand::History: m_history.Open(assistant); break;
    case ChatCommand::Rewind: m_page = Page::Rewind; break;
    case ChatCommand::Fork: assistant.Fork(tab.Lines().Entries().size()); break;
    case ChatCommand::Rename:
        if (asked.text.empty()) m_opensRename = true;
        else GiveName(assistant, tab, asked.text);
        break;
    case ChatCommand::Copy: ImGui::SetClipboardText(LastAnswer(tab).c_str()); break;
    case ChatCommand::Export: ImGui::SetClipboardText(ConversationText(tab).c_str()), app.Notify(LogLevel::Info, "Agent", "The conversation is in the clipboard, as Markdown"); break;
    case ChatCommand::Aside:
        if (asked.text.empty()) app.Notify(LogLevel::Info, "Agent", "Write the question after /btw");
        else if (!assistant.MustAskTrust(tab)) tab.AskAside(app, asked.text);
        break;
    case ChatCommand::Accounts: OpenPage(app, assistant, Page::Accounts); break;
    case ChatCommand::Servers: OpenPage(app, assistant, Page::Servers); break;
    case ChatCommand::Context: OpenPage(app, assistant, Page::Context); break;
    case ChatCommand::FocusView: GetSettings().layers.editor["agent.focus-view"] = !GetSettings().On("agent.focus-view"); break;
    case ChatCommand::Settings: app.settingSection = "Agent", app.OpenDocument("Settings"); break;
    default: break;
    }
}

void AssistantView::Do(App& app, Assistant& assistant, const EntryAction& action) {
    using Do = EntryAction::Kind;
    Conversation& tab = assistant.Active();
    switch (action.kind) {
    case Do::None: break;
    case Do::OpenLink: OpenLink(app, action.text); break;
    case Do::Fork: assistant.Fork(action.index); break;
    case Do::Rewind: tab.GiveBack(tab.RewindTo(action.index)), assistant.wantsFocus = true; break;
    case Do::RewindFiles: tab.RewindFiles(app, action.index, false); break;
    case Do::RewindBoth: tab.RewindFiles(app, action.index, true), assistant.wantsFocus = true; break;
    case Do::StopTask: tab.StopTask(action.text); break;
    case Do::ShowWork: // with all its steps, also those that the feed hides
        if (std::vector<ChatEntry>& entries = tab.Lines().Entries(); action.index < entries.size()) entries[action.index].drawn.showsSteps = true;
        m_places[&tab].workGoal = action.index, m_hidesWork = false, m_readsWork = !m_hasColumn; break;
    case Do::ShowMessage: m_places[&tab].goal = action.index, m_readsWork = false; break;
    }
}

void AssistantView::HandleKeys(App& app, Assistant& assistant, Place& place) {
    if (!m_hasKeys || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    Conversation& tab = assistant.Active();
    const std::vector<ChatEntry>& entries = tab.Lines().Entries();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && GetSettings().On("agent.escape-stops") && (tab.IsWorking() || tab.IsAwaited()) && tab.Questions().empty() && !m_composer.HasList()) tab.Stop(), m_composer.Focus();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) && place.page.HasSelection()) place.page.Copy();
    else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) && place.workPage.HasSelection()) place.workPage.Copy();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_T)) assistant.Reopen();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_F)) Do(app, assistant, Composer::Asked{ChatCommand::FocusView, ""});
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Tab)) { // the agents of the editor are reached from the one that started them
        const auto& tabs = assistant.Tabs();
        size_t next = assistant.ActiveIndex();
        do next = (next + 1) % tabs.size();
        while (tabs[next]->own && next != assistant.ActiveIndex());
        assistant.Show(next);
    }
    const bool goesUp = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_UpArrow), goesDown = ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_DownArrow);
    if (!goesUp && !goesDown) return;
    if (place.isAtEnd) place.prompt = entries.size();
    for (size_t i = place.prompt; goesUp ? i-- > 0 : ++i < entries.size();)
        if (entries[i].kind == Kind::Person) return void(place.goal = place.prompt = i);
    if (goesDown) place.isAtEnd = true;
}

/// The field of the message goes away when a question or another page takes its place, and ImGui then gives the keyboard to
/// some other panel. It stays in this one. Esc too: ImGui would use it to go from here to the block around this window.
void AssistantView::KeepKeys() {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const ImGuiWindow* focused = ImGui::GetCurrentContext()->NavWindow;
    if (focused && !focused->Active && ImGui::IsWindowChildOf(const_cast<ImGuiWindow*>(focused), window, false, false)) ImGui::FocusWindow(window);
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetActiveID() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) ImGui::SetKeyOwner(ImGuiKey_Escape, window->ID);
}

void AssistantView::Draw(App& app, Assistant& assistant) {
    m_pictures.Update();
    // A window of its own, to know if the keyboard is here. The rest of the workbench is in the same window as this one.
    if (std::exchange(m_takesKeys, false)) ImGui::SetNextWindowFocus();
    ImGui::BeginChild("##agent-panel", {0, 0}, 0, ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    m_hasKeys = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    m_from = ImGui::GetWindowPos(), m_to = {m_from.x + ImGui::GetWindowWidth(), m_from.y + ImGui::GetWindowHeight()}, m_seen = ImGui::GetFrameCount();
    switch (m_page) {
    case Page::Chat: DrawChat(app, assistant); break;
    case Page::Accounts: DrawPageTitle("Accounts"), m_accounts.Draw(app, assistant); break;
    case Page::Servers: DrawPageTitle("MCP servers"), m_servers.Draw(app, assistant); break;
    case Page::Context: DrawPageTitle("Memory of the model"), DrawContext(app, assistant); break;
    case Page::Rewind: DrawPageTitle("Go back"), DrawRewind(app, assistant); break;
    case Page::Agent: DrawAgent(app, assistant); break;
    case Page::Spending: DrawPageTitle("Spending"), m_spending.Draw(app, assistant); break;
    case Page::Task: DrawTask(assistant.Active()); break;
    case Page::Steps: DrawPageTitle("Steps"), m_steps.Draw(app); break;
    }
    m_servers.Update(app, assistant, m_page == Page::Servers);
    KeepKeys();
    ImGui::EndChild();
    if (std::exchange(m_wasChat, m_page == Page::Chat) != m_wasChat && m_wasChat) assistant.wantsFocus = true;
}

std::string AssistantView::State() const {
    constexpr const char* kPages[] = {"chat", "accounts", "servers", "context", "rewind", "agent", "spending", "task", "steps"};
    const std::string lines = m_page == Page::Accounts ? ",\"agentLogins\":" + m_accounts.State() : m_page == Page::Agent ? ",\"agentPageLines\":[" + m_agentLines + "]" : m_page == Page::Spending ? ",\"agentSpending\":" + m_spending.State() : m_page == Page::Servers ? ",\"agentServers\":" + m_servers.State() : m_page == Page::Steps ? ",\"agentStepsPage\":" + m_steps.State() : m_page == Page::Task ? ",\"agentTaskText\":" + Quoted(m_taskText) : "";
    const char* work = m_hasColumn ? "column" : m_readsWork ? "page" : "hidden";
    std::string frames;
    for (const WorkFrame& each : m_workFrames) frames += std::format("{}[{},{},{},{}]", frames.empty() ? "" : ",", each.frame, each.below, each.first, each.top);
    return "\"agentWorkFrames\":[" + frames + "],\"agentPage\":" + Quoted(kPages[static_cast<int>(m_page)]) + lines + ",\"agentWork\":" + Quoted(work) + (m_hasColumn || m_readsWork ? m_workState : "") + "," + m_composer.State() + "," + m_question.State();
}

} // namespace next
