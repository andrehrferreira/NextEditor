#include "agent/assistant_view.h"
#include "agent/assistant.h"
#include "agent/model_menu.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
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
#include <tuple>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

// Measures of the extension: messages with 20 around them and never wider than 680, the box of the message 16 from the edges.
constexpr float kSide = 16;
constexpr float kMostWide = 680;
constexpr float kTab = 28;
/// The tabs of a group keep this room beside the buttons of its conversation, or this share of the row when that is more.
constexpr float kTabsRoom = 240;
constexpr float kTabsShare = 0.6f;
constexpr float kFewestTabs = 100;
constexpr float kWidestName = 160; // of an account
constexpr float kAgentRow = 40; // two lines, as in the lists of VS Code that have a detail
/// The work has a column of its own from this width of the panel on, with this share of it.
constexpr float kWideFrom = 760;
constexpr float kWorkShare = 0.38f;
constexpr float kNarrowestWork = 300;
constexpr float kWidestWork = 560;
constexpr size_t kShownAgents = 4;
constexpr size_t kKeptFrames = 200;
constexpr double kAskOthersEvery = 300;
constexpr const char* kSite = "https://claude.com/claude-code";
constexpr const char* kWords[] = {"Working", "Thinking it over", "Looking around", "Putting it together", "Weighing it", "Sketching", "Tinkering", "Following the thread"};

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

/// A box over the message with something to decide. Its height is that of what is inside.
struct Card {
    explicit Card(const char* id, float width, ImU32 edge = color::kLine) {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(10), Px(metric::kMargin)));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kLargeCorner));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
        ImGui::PushStyleColor(ImGuiCol_Border, edge);
        ImGui::BeginChild(id, {width, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
    }
    ~Card() { ImGui::EndChild(); }
    Card(const Card&) = delete;
    Card& operator=(const Card&) = delete;
};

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

std::string TimeText(double seconds) { return seconds >= 60 ? std::format("{:.0f}m {:.0f}s", std::floor(seconds / 60), std::fmod(seconds, 60)) : std::format("{:.0f}s", seconds); }

std::string TokensText(double tokens) { return tokens >= 1e6 ? std::format("{:.1f}M", tokens / 1e6) : tokens >= 1000 ? std::format("{:.0f}k", tokens / 1000) : std::format("{:.0f}", tokens); }

/// "43% of the session is used", in as few letters as possible.
std::string RoomText(const Account& account) {
    if (const int64_t until = account.FullUntil(Now())) return "full until " + ClockText(until);
    const AccountLimit* fullest = account.Fullest(Now());
    return fullest ? std::format("{:.0f}% used", fullest->used * 100) : "";
}

/// The account of a conversation in the row of the tabs, and what its tooltip says.
struct AccountLook {
    const char* image = icon::kUser;
    std::string name;
    std::string note;
    std::string tip;
    bool isWarning = false;
};

AccountLook LookOf(const Assistant& assistant) {
    const Conversation& tab = assistant.Active();
    if (tab.ProviderId() != "claude") {
        const ProviderAccount& account = assistant.shared.providerAccounts.Active(tab.ProviderId());
        double used = -1; // only Antigravity tells its limits, and only those of its default account
        if (tab.ProviderId() == "antigravity" && account.folder.empty())
            for (const AgyUsageLimit& limit : assistant.shared.agyLimits)
                if (!limit.disabled) used = std::max(used, limit.used);
        const bool isOut = tab.ProviderId() == "antigravity" && assistant.shared.agyNeedsLogin;
        const std::string note = isOut ? "not logged in" : used >= 1 ? "limit reached" : used >= 0 ? std::format("{:.0f}%", used * 100) : "";
        const std::string name = tab.ProviderName() + (account.id.empty() ? "" : " (" + account.name + ")");
        return {icon::kUser, name, note.empty() ? "" : " · " + note, name + (note.empty() ? "" : ", " + note) + "\nThe agent and account that this conversation uses. Click to go on with another one", isOut || used >= 0.8};
    }
    if (tab.HasOtherModel()) {
        const std::string cost = CostText(tab.Cost());
        return {icon::kSparkles, NameOfOtherModel(tab.ModelOfOthers()), cost.empty() ? "" : " · " + cost, OtherModelTip(assistant, tab)};
    }
    const Account& account = assistant.Shown();
    const AccountLimit* fullest = account.Fullest(Now());
    const bool isOut = account.state == Account::State::Out, isFull = account.FullUntil(Now()) > 0;
    const std::string room = isOut ? "not logged in" : RoomText(account), note = isOut || isFull ? room : fullest ? std::format("{:.0f}%", fullest->used * 100) : "";
    return {icon::kUser, account.name, note.empty() ? "" : " · " + note, account.name + (room.empty() ? "" : ", " + room) + "\nThe account of Claude Code that the conversations of this project use. Click to go on with another one", isOut || isFull || (fullest && fullest->used >= 0.8)};
}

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

/// Under the mouse, what each number is.
std::string TokenTip(const TokenUse& use) {
    return std::format("\u2191 New input: {} tokens, with what was written to the cache\n\u2193 Output: {} tokens, with the thinking\nRead again from the cache: {} tokens, for about a tenth of the price", WholeCount(use.input), WholeCount(use.output), WholeCount(use.cache));
}
std::string TokenText(const TokenUse& use) { return "\u2191" + ShortCount(use.input) + " \u2193" + ShortCount(use.output); }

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
    ImGui::Separator();
    const bool isFocused = GetSettings().On("agent.focus-view");
    if (MenuEntry("Focus view", isFocused ? icon::kCheck : icon::kEye, "Ctrl+Alt+F")) Do(app, assistant, Composer::Asked{ChatCommand::FocusView, ""});
    if (MenuEntry("Settings", icon::kSettings)) Do(app, assistant, Composer::Asked{ChatCommand::Settings, ""});
}

void AssistantView::DrawAccountMenu(App& app, Assistant& assistant) {
    if (!BeginMenuPopup("##account")) return;
    Conversation& tab = assistant.Active();
    const auto installed = assistant.shared.InstalledProviders();
    if (installed.size() > 1) {
        ImGui::SeparatorText("Provider");
        for (const ProviderSpec* spec : installed) {
            if (MenuEntry(spec->name.c_str(), tab.ProviderId() == spec->id ? icon::kCheck : icon::kUser))
                tab.SetProvider(spec->id), assistant.wantsFocus = true;
        }
        ImGui::Separator();
    }
    const Account* chosen = nullptr;
    if (tab.ProviderId() == "claude") {
        Accounts& accounts = assistant.shared.accounts;
        ImGui::SeparatorText("Go on with");
        for (const auto& account : accounts.All()) {
            ImGui::PushID(account.get());
            if (!account->service.empty()) {
                ImGui::PopID();
                continue; // its models are below
            }
            const bool isUsed = account.get() == &assistant.Shown(), isOut = account->state == Account::State::Out;
            const std::string note = isOut ? "not logged in" : RoomText(*account);
            if (MenuEntry(account->name.c_str(), isUsed ? icon::kCheck : icon::kUser, note.c_str(), false, !isOut) && !isUsed) chosen = account.get();
            if (!account->detail.empty()) Tooltip(account->detail.c_str());
            ImGui::PopID();
        }
        DrawOtherModels(app, assistant, m_otherModel);
        ImGui::Separator();
    } else {
        ProviderAccounts& provAccounts = assistant.shared.providerAccounts;
        const auto& list = provAccounts.List(tab.ProviderId());
        if (list.size() > 1) {
            const std::string activeId = provAccounts.Active(tab.ProviderId()).id;
            ImGui::SeparatorText("Account");
            for (const ProviderAccount& acc : list) {
                const bool isUsed = acc.id == activeId;
                if (MenuEntry(acc.name.c_str(), isUsed ? icon::kCheck : icon::kUser) && !isUsed) {
                    provAccounts.Use(tab.ProviderId(), acc.id);
                    tab.Rest();
                    assistant.shared.hasChanged = true;
                    assistant.wantsFocus = true;
                }
            }
            ImGui::Separator();
        }
    }
    if (MenuEntry("Accounts and limits...", icon::kUsers)) OpenPage(app, assistant, Page::Accounts);
    ImGui::EndPopup();
    if (chosen) assistant.UseAccount(app, *chosen, false), assistant.wantsFocus = true;
}

float AssistantView::FitTop(const Assistant& assistant, float width, float tabs) {
    const float buttons = 4 * Px(metric::kAction + 2), more = Px(metric::kAction + 2), before = Px(metric::kGap);
    float name = 0, image = 0;
    if (assistant.HasProgram()) {
        const AccountLook look = LookOf(assistant);
        PushText(nullptr, metric::kSmallText);
        image = ImGui::CalcTextSize(look.image).x + 2 * Px(metric::kGap);
        name = image + Px(metric::kGap) + std::min(ImGui::CalcTextSize(look.name.c_str()).x, Px(kWidestName)) + ImGui::CalcTextSize(look.note.c_str()).x;
        ImGui::PopFont();
    }
    const float kept = std::min(tabs, std::max(Px(kTabsRoom), width * kTabsShare)); // tabs that need less leave the rest
    if (width - before - buttons - name >= kept) m_top = {true, name, before + buttons + name};
    else if (width - before - more - name >= kept) m_top = {false, name, before + more + name};
    else if (width - before - more - image >= Px(kFewestTabs)) m_top = {false, image, before + more + image};
    else m_top = {false, 0, before + more};
    return m_top.width;
}

void AssistantView::DrawAccount(App& app, Assistant& assistant) {
    const AccountLook look = LookOf(assistant);
    if (m_top.account > 0) {
        const ImVec2 size{m_top.account, Px(metric::kAction)}, from = ImGui::GetCursorScreenPos(), to{from.x + size.x, from.y + size.y};
        if (ImGui::InvisibleButton("##account-top", size)) m_opensAccount = m_usedTop = true;
        const bool isOver = ImGui::IsItemHovered();
        Tooltip(look.tip.c_str());
        NameItem("Account");
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (isOver) draw->AddRectFilled(from, to, color::kHover, Px(metric::kCorner));
        PushText(nullptr, metric::kSmallText);
        const float y = from.y + ImFloor((size.y - ImGui::GetFontSize()) / 2), image = ImGui::CalcTextSize(look.image).x + 2 * Px(metric::kGap);
        const ImU32 tint = isOver ? color::kText : color::kMuted;
        const bool hasName = size.x > image;
        draw->AddText({from.x + Px(metric::kGap), y}, look.isWarning && !hasName ? color::kGold : tint, look.image);
        if (hasName) {
            const float note = to.x - Px(metric::kGap) - ImGui::CalcTextSize(look.note.c_str()).x;
            ImGui::PushStyleColor(ImGuiCol_Text, tint);
            ImGui::RenderTextEllipsis(draw, {from.x + image, y}, {note, to.y}, note, look.name.c_str(), nullptr, nullptr);
            ImGui::PopStyleColor();
            draw->AddText({note, y}, look.isWarning ? color::kGold : tint, look.note.c_str());
        }
        ImGui::PopFont();
    }
    if (std::exchange(m_opensAccount, false)) {
        ImGui::OpenPopup("##account");
        if (assistant.Active().ProviderId() == "claude") {
            for (const auto& each : assistant.shared.accounts.All())
                if (each->state == Account::State::Unknown) assistant.shared.accounts.AskStatus(*each);
        }
    }
    ImGui::SetNextWindowPos({ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y + Px(metric::kGap)}, ImGuiCond_Always, {1, 0});
    DrawAccountMenu(app, assistant);
}

void AssistantView::ShowWork(bool shows, bool isWide) {
    m_page = Page::Chat;
    if (isWide) m_hidesWork = !shows;
    m_readsWork = shows && !isWide;
}

void AssistantView::DrawTop(App& app, Assistant& assistant, float width) {
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + Px(metric::kGap));
    const float end = ImGui::GetCursorScreenPos().x + m_top.width - Px(metric::kGap);
    const bool isWide = IsWide(width), seesWork = m_page == Page::Chat && (isWide ? !m_hidesWork : m_readsWork);
    const char* work = seesWork ? "Hide the work" : "Show the work";
    if (m_top.hasButtons) {
        if (IconButton("work", icon::kActivity, work, seesWork)) ShowWork(!seesWork, isWide), m_usedTop = true;
        ImGui::SameLine(0, Px(2));
        if (IconButton("history", icon::kHistory, "Conversations of before")) m_history.Open(assistant), m_usedTop = true;
        ImGui::SameLine(0, Px(2));
        if (IconButton("new", icon::kPlus, "New conversation  (Shift+Alt+Y)")) Do(app, assistant, Composer::Asked{ChatCommand::Clear, ""});
        ImGui::SameLine(0, Px(2));
    }
    if (IconButton("menu", icon::kEllipsis, "More")) ImGui::OpenPopup("##menu"), m_usedTop = true;
    const ImVec2 under{ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y + Px(metric::kGap)};
    ImGui::SetNextWindowPos(under, ImGuiCond_Always, {1, 0});
    if (BeginMenuPopup("##menu")) {
        if (!m_top.hasButtons) {
            if (MenuEntry(work, icon::kActivity)) ShowWork(!seesWork, isWide);
            if (MenuEntry("Conversations of before", icon::kHistory)) m_history.Open(assistant);
            if (MenuEntry("New conversation", icon::kPlus, "Shift+Alt+Y")) Do(app, assistant, Composer::Asked{ChatCommand::Clear, ""});
            if (m_top.account == 0 && assistant.HasProgram() && MenuEntry("Account...", icon::kUser, LookOf(assistant).note.c_str())) m_opensAccount = true;
            ImGui::Separator();
        }
        DrawMenu(app, assistant);
        ImGui::EndPopup();
    }
    if (m_top.account > 0) ImGui::SameLine(0, Px(2));
    DrawAccount(app, assistant);
    m_history.Draw(app, assistant, end, under.y, std::min(Px(420), width - 2 * Px(metric::kMargin)));
    DrawRename(assistant);
    // A click up here is as one in the panel, which gets the keyboard when no menu is open any more.
    if (!m_usedTop || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    m_usedTop = false, m_takesKeys = ImGui::IsWindowFocused();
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
            : assistant.Active().HasOtherModel()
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
    const std::string status = tab.IsStopping() ? "Stopping" : tab.Status() == "compacting" ? "Making the memory smaller" : kWords[static_cast<size_t>(seconds / 12) % std::size(kWords)];
    ImGui::SetCursorPosX(left + Px(30));
    ImGui::AlignTextToFramePadding();
    Tinted((status + "...").c_str(), brand::kCyan);
    ImGui::SameLine(0, Px(metric::kMargin));
    Tinted((TimeText(seconds) + (GetSettings().On("agent.escape-stops") ? "   Esc to stop" : "")).c_str(), color::kFaint);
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
    if (tab.IsReading()) Muted("Reading the conversation...");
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
    if (tab.IsWorking() && tab.Questions().empty()) DrawWorking(tab, left);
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

void AssistantView::DrawLimitCard(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    if (tab.ProviderId() != "claude") {
        const Card card("##limit", ImGui::GetContentRegionAvail().x, color::kGold);
        Wrapped(tab.ProviderName() + " reached its quota or rate limit.", color::kText);
        const auto installed = assistant.shared.InstalledProviders();
        const ProviderSpec* alt = nullptr;
        for (const ProviderSpec* spec : installed)
            if (spec->id != tab.ProviderId()) {
                alt = spec;
                break;
            }
        if (alt) {
            Wrapped("Switch to " + alt->name + " with a handoff of this conversation, or wait for your quota to reset.", color::kMuted, metric::kSmallText);
            ImGui::Dummy({0, Px(2)});
            if (TextButton(icon::kRepeat, ("Switch to " + alt->name).c_str(), true)) tab.SetProvider(alt->id), tab.Continue(app), assistant.wantsFocus = true;
            ImGui::SameLine();
        } else {
            Wrapped("Your message is kept here, and goes when you try again.", color::kMuted, metric::kSmallText);
            ImGui::Dummy({0, Px(2)});
        }
        if (TextButton(icon::kRefreshCw, "Try again")) tab.Continue(app);
        ImGui::SameLine();
        if (TextButton(icon::kUsers, "Accounts")) OpenPage(app, assistant, Page::Accounts);
        return;
    }
    Accounts& accounts = assistant.shared.accounts;
    const Account& used = tab.GoesOnWith();
    if (const double now = ImGui::GetTime(); now >= m_askOthersAt) { // to offer only those that have room
        m_askOthersAt = now + kAskOthersEvery;
        for (const auto& account : accounts.All())
            if (account->isOn && account.get() != &used) accounts.AskStatus(*account), accounts.AskUsage(*account);
    }
    const Card card("##limit", ImGui::GetContentRegionAvail().x, color::kGold);
    const int64_t until = used.FullUntil(Now());
    const bool hasReturned = !until && used.limitsRead && !used.limits.empty();
    Wrapped(used.name + (hasReturned ? " has room again." : " reached its limit" + (until ? " and starts again at " + ClockText(until) : "") + "."), color::kText);
    if (assistant.IsLookingForAccount()) return Wrapped("Looking for the account of yours with the most room...", color::kMuted, metric::kSmallText);
    const std::vector<Account*> rested = accounts.WithRoom(used);
    if (rested.empty()) {
        const int64_t first = accounts.FirstReturn();
        const auto owner = std::ranges::find_if(accounts.All(), [&](const auto& account) { return first && account->FullUntil(Now()) == first; });
        if (first && owner != accounts.All().end() && accounts.All().size() > 1) Wrapped("None of your accounts has room now. The first is " + (*owner)->name + ", at " + ClockText(first) + ".", color::kMuted, metric::kSmallText);
        Wrapped("Your message is kept here, and goes when you say so.", color::kMuted, metric::kSmallText);
    } else {
        Wrapped("Go on with another account of yours? The conversation goes with it, and your message is sent again.", color::kMuted, metric::kSmallText);
    }
    ImGui::Dummy({0, Px(2)});
    const Account* chosen = nullptr;
    for (const Account* account : rested) {
        ImGui::PushID(account);
        const std::string room = RoomText(*account);
        if (TextButton(icon::kUser, ("Go on with " + account->name + (room.empty() ? "" : ", " + room)).c_str(), account == rested.front())) chosen = account;
        ImGui::PopID();
    }
    if (TextButton(icon::kRefreshCw, "Try again with this one", hasReturned)) tab.Continue(app);
    ImGui::SameLine();
    if (TextButton(icon::kUsers, "Accounts")) OpenPage(app, assistant, Page::Accounts);
    if (!accounts.isAutomatic && accounts.All().size() > 1 && DrawAutomatic(assistant, "Always do this")) assistant.wantsFocus = true;
    if (chosen) assistant.UseAccount(app, *chosen, false), assistant.wantsFocus = true;
}

void AssistantView::DrawLoginCard(Assistant& assistant) {
    Conversation& tab = assistant.Active();
    if (tab.Provider() == AgentProvider::Antigravity) {
        const Card card("##login", ImGui::GetContentRegionAvail().x, color::kGold);
        Wrapped("Antigravity CLI is not logged in.", color::kText);
        Wrapped("Log in with your Antigravity account in the terminal window that opens, or switch to Claude Code.", color::kMuted, metric::kSmallText);
        if (TextButton(icon::kLogIn, "Log in", true)) {
            static ChildProcess loginProcess;
            if (OpenProviderLogin(loginProcess, *assistant.shared.FindProvider("antigravity"), assistant.shared.providerAccounts.ActiveFolder("antigravity"), true)) assistant.shared.agyNeedsLogin = false;
        }
        if (!assistant.shared.program.empty()) {
            ImGui::SameLine();
            if (TextButton(icon::kRepeat, "Switch to Claude Code")) tab.SetProvider(AgentProvider::Claude), assistant.wantsFocus = true;
        }
        ImGui::SameLine();
        if (TextButton(icon::kUsers, "Accounts")) m_page = Page::Accounts, m_accounts.Open(assistant);
        return;
    }
    Accounts& accounts = assistant.shared.accounts;
    Account& used = assistant.Active().GoesOnWith();
    const Card card("##login", ImGui::GetContentRegionAvail().x, color::kGold);
    Wrapped(used.isLoggingIn ? "Finish the login of " + used.name + " in the window that opened." : used.name + " is not logged in.", color::kText);
    if (used.isLoggingIn) {
        if (DrawWaitingLogin(assistant, used)) return;
    } else if (TextButton(icon::kLogIn, "Log in", true)) {
        accounts.Login(used, true);
    }
    ImGui::SameLine();
    if (TextButton(icon::kUsers, "Accounts")) m_page = Page::Accounts, m_accounts.Open(assistant);
}

void AssistantView::DrawTrustCard(Assistant& assistant) {
    const std::filesystem::path& folder = assistant.Active().Folder();
    const Card card("##trust", ImGui::GetContentRegionAvail().x, color::kGold);
    Wrapped("Do you trust the files of \"" + PathText(folder.filename()) + "\"?", color::kText);
    const Conversation& tab = assistant.Active();
    const std::string why = tab.ProviderId() == "claude" ? "It has settings of Claude Code, in .claude or .mcp.json, and those can start programs of this computer. Claude starts here only after your yes."
                                                         : std::format("{0} reads the files of this folder, and those can start programs of this computer. {0} starts here only after your yes.", tab.ProviderName());
    Wrapped(why, color::kMuted, metric::kSmallText);
    if (TextButton(icon::kCheck, "Yes, I trust it", true)) assistant.Trust(folder), assistant.wantsFocus = true;
}

void AssistantView::DrawAgainCard(App& app, Conversation& tab) {
    const Card card("##again", ImGui::GetContentRegionAvail().x);
    Wrapped("The last message did not end well. It is kept, and can go again.", color::kMuted, metric::kSmallText);
    if (TextButton(icon::kRefreshCw, "Try again", true)) tab.Continue(app);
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

void AssistantView::DrawAgentRow(App& app, Conversation& tab, const RunningAgent& agent, float width, Place* place) {
    const float height = Px(kAgentRow), side = Px(6), stop = Px(metric::kAction), text = Px(24), buttons = (place ? 2 : 1) * stop + (place ? Px(2) : 0);
    const ImVec2 from = ImGui::GetCursorScreenPos(), to{from.x + width, from.y + height};
    const ChatEntry* entry = tab.Lines().FindTool(agent.tool);
    const std::string& name = agent.name;
    const std::string doing = DoingOf(app, agent, entry), time = TimeText(static_cast<double>(std::max<int64_t>(0, Now() - agent.started)));
    const bool isShown = place && place->workOwner == name;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImGui::BeginDisabled(!entry && !place);
    const bool isPressed = ImGui::InvisibleButton("##open", {width - buttons - Px(metric::kGap), height});
    ImGui::EndDisabled();
    NameItem(agent.name);
    const std::string click = place ? isShown ? "\nClick to see the steps of all" : "\nClick to see only its steps" : entry ? "\nClick to see its conversation" : "";
    const TokenUse use = tab.Lines().TokensOf(agent.tool);
    const std::string tokens = use.input + use.output + use.cache > 0 ? TokenText(use) : "";
    const int64_t context = tab.Lines().ContextOf(agent.tool), most = HandOverAt();
    const bool isLong = most > 0 && context >= most;
    Tooltip((agent.name + (agent.kind.empty() || agent.kind == agent.name ? "" : "  (" + agent.kind + ")") + "\n" + doing + (tokens.empty() ? "" : "\n" + TokenTip(use)) + (isLong ? "\nIts context has " + ShortCount(context) + " tokens, and each step reads all of it again. It was asked to hand over to a new agent" : "") + click).c_str());
    if (ImGui::IsItemHovered() || isShown) draw->AddRectFilled({from.x - side, from.y}, {to.x + side, to.y}, isShown ? color::kSelection : color::kHover, Px(metric::kSmallCorner));
    if (isPressed && place) place->workOwner = isShown ? std::nullopt : std::optional<std::string>(name), place->workIsAtEnd = true;
    else if (isPressed) m_agent = agent.tool, m_agentPlace = {}, m_page = Page::Agent;
    const float right = to.x - buttons - Px(metric::kGap), first = from.y + Px(2), second = first + Px(metric::kLine);
    // Its face, with a line that turns around it while it works.
    const ImVec2 face{from.x + Px(9), first + Px(metric::kLine) / 2};
    DrawFace(draw, face, Px(15), FaceOf(name), agent.isStopping ? 0.4f : 1);
    if (!agent.isStopping) {
        const float turn = static_cast<float>(std::fmod(ImGui::GetTime() * 5, 2 * IM_PI));
        draw->PathArcTo(face, Px(10), turn, turn + 1.8f);
        draw->PathStroke(brand::kCyan, 0, Px(1.5f));
    }
    PushText(nullptr, metric::kSmallText);
    const float timeFrom = right - ImGui::CalcTextSize(time.c_str()).x;
    draw->AddText({timeFrom, first + ImFloor((Px(metric::kLine) - ImGui::GetFontSize()) / 2)}, color::kFaint, time.c_str());
    ImGui::PushStyleColor(ImGuiCol_Text, doing.starts_with("Waits") ? color::kGold : color::kMuted);
    const float tokensFrom = right - ImGui::CalcTextSize(tokens.c_str()).x, doingTo = tokens.empty() ? right : tokensFrom - Px(metric::kGap);
    ImGui::RenderTextEllipsis(draw, {from.x + text, second}, {doingTo, to.y}, doingTo, doing.c_str(), nullptr, nullptr);
    draw->AddText({tokensFrom, second}, isLong ? color::kGold : color::kFaint, tokens.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::RenderTextEllipsis(draw, {from.x + text, first + ImFloor((Px(metric::kLine) - ImGui::GetFontSize()) / 2)}, {timeFrom - Px(metric::kMargin), second}, timeFrom - Px(metric::kMargin), agent.name.c_str(), nullptr, nullptr);
    ImGui::SetCursorScreenPos({to.x - buttons, from.y + ImFloor((height - stop) / 2)});
    if (place) {
        ImGui::BeginDisabled(!entry);
        if (IconButton("conversation", icon::kMessageSquare, "See its conversation")) m_agent = agent.tool, m_agentPlace = {}, m_page = Page::Agent;
        ImGui::EndDisabled();
        ImGui::SameLine(0, Px(2));
    }
    if (IconButton("stop", icon::kSquare, "Stop this agent", false, !agent.isStopping)) tab.StopTask(std::string(agent.task));
    ImGui::SetCursorScreenPos({from.x, to.y});
}

void AssistantView::DrawAgents(App& app, Conversation& tab, float width, float rows, Place* place) {
    const std::vector<RunningAgent>& agents = tab.Lines().Agents();
    const std::vector<const BackgroundTask*> tasks = tab.Lines().Background().Shown();
    if (agents.empty() && tasks.empty()) return;
    const Card card("##agents", width);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    PushText(nullptr, metric::kSmallText);
    std::string title = agents.empty() ? "" : agents.size() == 1 ? "1 agent is working" : std::format("{} agents are working", agents.size());
    if (const std::string behind = BackgroundText(tab.Lines().Background().Working()); !behind.empty()) title += (title.empty() ? "" : ", ") + behind;
    Tinted(title.empty() ? "Ended in the background" : title.c_str(), color::kMuted);
    ImGui::PopFont();
    ImGui::Dummy({0, Px(metric::kGap)});
    // The rows go as far as the edge of the card at both sides, for the color under the mouse.
    const float side = Px(6), inner = ImGui::GetContentRegionAvail().x;
    const float shown = rows > 0 ? std::max(rows, Px(kAgentRow)) : static_cast<float>(std::min(agents.size() + tasks.size(), kShownAgents)) * Px(kAgentRow);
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
    for (const BackgroundTask* task : tasks) {
        ImGui::PushID(task->id.c_str());
        DrawTaskRow(tab, *task, room, Px(kAgentRow));
        ImGui::PopID();
    }
    ImGui::Dummy({0, 0});
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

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
        Tooltip("Stops the answer, and the agent goes on from there with the other account");
    }
    if (!m_hasColumn) DrawTodos(tab, place, width), DrawAgents(app, tab, width);
    const bool isAsked = !tab.Questions().empty();
    const bool isClaude = tab.Provider() == AgentProvider::Claude;
    if (!isAsked) {
        if (!tab.Queue().empty()) {
            const auto& queue = tab.Queue();
            const Card card("##queue", width);
            PushText(GetFonts().bold, metric::kTinyText);
            Tinted(std::format("{} in queue", queue.size()).c_str(), color::kMuted);
            ImGui::PopFont();
            std::string removeId, editId, sendNowId;
            for (size_t i = 0; i < queue.size(); ++i) {
                const auto& queued = queue[i];
                ImGui::PushID(queued.id.c_str());
                std::string preview = queued.draft.text;
                std::ranges::replace(preview, '\n', ' ');
                std::ranges::replace(preview, '\r', ' ');
                if (preview.empty()) preview = "(attachment)";
                const float controls = Px(78);
                ImGui::AlignTextToFramePadding();
                ClippedText(std::format("#{}  {}", i + 1, preview).c_str(), std::max(Px(40), ImGui::GetContentRegionAvail().x - controls), color::kText);
                ImGui::SameLine();
                AlignRight(controls);
                if (IconButton("edit", icon::kPencil, "Edit queued message")) editId = queued.id;
                ImGui::SameLine(0, Px(2));
                if (IconButton("now", icon::kArrowUp, "Stop current turn and send this now")) sendNowId = queued.id;
                ImGui::SameLine(0, Px(2));
                if (IconButton("drop", icon::kX, "Remove from queue")) removeId = queued.id;
                ImGui::PopID();
            }
            if (!editId.empty()) tab.EditQueued(editId), assistant.wantsFocus = true;
            else if (!sendNowId.empty()) tab.SendQueuedNow(app, sendNowId);
            else if (!removeId.empty()) tab.RemoveQueued(removeId);
        }
        if (assistant.HasProgram() && assistant.MustAskTrust(tab)) DrawTrustCard(assistant);
        else if (tab.IsBlocked() && tab.CanContinue()) DrawLimitCard(app, assistant);
        else if (isClaude && !assistant.shared.program.empty() && (used.state == Account::State::Out || used.isLoggingIn)) DrawLoginCard(assistant);
        else if (tab.ProviderId() == "antigravity" && !assistant.shared.agyProgram.empty() && assistant.shared.agyNeedsLogin) DrawLoginCard(assistant);
        else if (tab.CanContinue()) DrawAgainCard(app, tab);
        Do(app, assistant, m_composer.Draw(app, assistant, m_pictures, width));
    }
    m_question.Draw(app, tab, width, m_hasKeys);
    if (isAsked && tab.Questions().empty() && m_hasKeys) assistant.wantsFocus = true; // the box of the message comes back, for the next one
    ImGui::Dummy({0, Px(6)});
    ImGui::EndChild();
    ImGui::PopStyleVar();
    m_bottom = ImGui::GetCursorPosY() - top;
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
    if (tab.Lines().Agents().empty() && tab.Lines().Background().Shown().empty()) {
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

void AssistantView::DrawServers(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##servers", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    Wrapped("Programs that give the agent more tools. The one of the editor is always there, with nothing to set up.", color::kMuted, metric::kSmallText);
    if (const std::string why = tab.ProviderId() == "antigravity" ? assistant.shared.WhyNoAgyCommands() : ""; !why.empty()) Wrapped("The other ones are listed " + why + ".", color::kMuted, metric::kSmallText);
    if (TextButton(icon::kRefreshCw, "Look again")) tab.AskServers(app);
    ImGui::Spacing();
    if (tab.Servers().empty()) Muted("Loading MCP servers...");
    for (const ServerState& server : tab.Servers()) {
        const Card card(server.name.c_str(), ImGui::GetContentRegionAvail().x);
        const bool isOn = server.state != "disabled", isGood = server.state == "connected", isBad = server.state == "failed" || server.state == "needs-auth";
        PushText(GetFonts().bold, metric::kText);
        ImGui::TextUnformatted(server.name.c_str());
        ImGui::PopFont();
        ImGui::SameLine();
        Tinted((server.state == "needs-auth" ? "needs a login, with /mcp in the terminal of Claude Code" : server.state).c_str(), isGood ? color::kGreen : isBad ? color::kGold : color::kFaint);
        if (!server.problem.empty()) Wrapped(server.problem, color::kRed, metric::kSmallText);
        if (server.name == "nexteditor") continue;
        if (TextButton(isOn ? icon::kEyeOff : icon::kEye, isOn ? "Turn off" : "Turn on")) tab.ChangeServer(server.name, !isOn), tab.AskServers(app);
        ImGui::SameLine();
        if (isOn && TextButton(icon::kRefreshCw, "Connect again")) tab.ReconnectServer(server.name), tab.AskServers(app);
    }
    ImGui::EndChild();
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
    if (isRunning) {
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
    if (page == Page::Servers && !assistant.MustAskTrust(assistant.Active())) assistant.Active().AskServers(app);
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
    case Do::ShowWork: m_places[&tab].workGoal = action.index, m_hidesWork = false, m_readsWork = !m_hasColumn; break;
    case Do::ShowMessage: m_places[&tab].goal = action.index, m_readsWork = false; break;
    }
}

void AssistantView::HandleKeys(App& app, Assistant& assistant, Place& place) {
    if (!m_hasKeys || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    Conversation& tab = assistant.Active();
    const std::vector<ChatEntry>& entries = tab.Lines().Entries();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && GetSettings().On("agent.escape-stops") && tab.IsWorking() && tab.Questions().empty() && !m_composer.HasList()) tab.Stop(), m_composer.Focus();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) && place.page.HasSelection()) place.page.Copy();
    else if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C) && place.workPage.HasSelection()) place.workPage.Copy();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_T)) assistant.Reopen();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_F)) Do(app, assistant, Composer::Asked{ChatCommand::FocusView, ""});
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Tab)) assistant.Show((assistant.ActiveIndex() + 1) % assistant.Tabs().size());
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
    case Page::Servers: DrawPageTitle("MCP servers"), DrawServers(app, assistant); break;
    case Page::Context: DrawPageTitle("Memory of the model"), DrawContext(app, assistant); break;
    case Page::Rewind: DrawPageTitle("Go back"), DrawRewind(app, assistant); break;
    case Page::Agent: DrawAgent(app, assistant); break;
    case Page::Spending: DrawPageTitle("Spending"), m_spending.Draw(app, assistant); break;
    case Page::Task: DrawTask(assistant.Active()); break;
    }
    KeepKeys();
    ImGui::EndChild();
    if (std::exchange(m_wasChat, m_page == Page::Chat) != m_wasChat && m_wasChat) assistant.wantsFocus = true;
}

std::string AssistantView::State() const {
    constexpr const char* kPages[] = {"chat", "accounts", "servers", "context", "rewind", "agent", "spending", "task"};
    const std::string lines = m_page == Page::Agent ? ",\"agentPageLines\":[" + m_agentLines + "]" : m_page == Page::Spending ? ",\"agentSpending\":" + m_spending.State() : m_page == Page::Task ? ",\"agentTaskText\":" + Quoted(m_taskText) : "";
    const char* work = m_hasColumn ? "column" : m_readsWork ? "page" : "hidden";
    std::string frames;
    for (const WorkFrame& each : m_workFrames) frames += std::format("{}[{},{},{},{}]", frames.empty() ? "" : ",", each.frame, each.below, each.first, each.top);
    return "\"agentWorkFrames\":[" + frames + "],\"agentPage\":" + Quoted(kPages[static_cast<int>(m_page)]) + lines + ",\"agentWork\":" + Quoted(work) + (m_hasColumn || m_readsWork ? m_workState : "") + "," + m_composer.State() + "," + m_question.State();
}

} // namespace next
