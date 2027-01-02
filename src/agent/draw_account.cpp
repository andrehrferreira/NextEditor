#include "agent/assistant_view.h"
#include "agent/assistant.h"
#include "agent/model_menu.h"
#include "agent/view_parts.h"
#include "app/app.h"
#include "platform/files.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

/// The tabs of a group keep this room beside the buttons of its conversation, or this share of the row when that is more.
constexpr float kTabsRoom = 240;
constexpr float kTabsShare = 0.6f;
constexpr float kFewestTabs = 100;
constexpr float kWidestName = 160; // of an account
constexpr double kAskOthersEvery = 300;
constexpr const char* kGoesOn = "Your message is kept here, and goes by itself then.";

void SayReached(const std::string& name, int ceiling, int64_t until) {
    const std::string text = std::format("{} reached the {}% of the week that you allow.{}", name, ceiling, until ? " It opens again at " + ClockText(until) + "." : "");
    ImGui::BeginGroup();
    Wrapped(text, color::kText);
    ImGui::EndGroup();
    NameItem(text);
}

/// "43% of the session is used", in as few letters as possible.
std::string RoomText(const Account& account) {
    if (const std::string full = FullText(account); !full.empty()) return full;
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
        double used = -1; // Antigravity tells its limits per account on POSIX, and for its default account on Windows
        if (tab.ProviderId() == "antigravity") {
            const auto found = assistant.shared.agyLimitsByAccount.find(account.id);
            if (found != assistant.shared.agyLimitsByAccount.end())
                for (const AgyUsageLimit& limit : found->second)
                    if (!limit.disabled) used = std::max(used, limit.used);
            if (used < 0 && account.folder.empty())
                for (const AgyUsageLimit& limit : assistant.shared.agyLimits)
                    if (!limit.disabled) used = std::max(used, limit.used);
        }
        const bool isOut = tab.ProviderId() == "antigravity" && assistant.shared.agyNeedsLogin;
        const std::string note = isOut ? "not logged in" : used >= 1 ? "limit reached" : used >= 0 ? std::format("{:.0f}%", used * 100) : "";
        const std::string name = tab.ProviderName() + (account.id.empty() ? "" : " (" + account.name + ")");
        return {icon::kUser, name, note.empty() ? "" : " · " + note, name + (note.empty() ? "" : ", " + note) + "\nThe agent and account that this conversation uses. Click to go on with another one", isOut || used >= 0.8};
    }
    if (tab.HasOtherModel()) {
        const std::string cost = CostToShow(tab);
        return {icon::kSparkles, NameOfOtherModel(tab.ModelOfOthers()), cost.empty() ? "" : " · " + cost, OtherModelTip(assistant, tab)};
    }
    const Account& account = assistant.Shown();
    const AccountLimit* fullest = account.Fullest(Now());
    const bool isOut = account.state == Account::State::Out, isFull = account.FullUntil(Now()) > 0;
    const std::string room = isOut ? "not logged in" : RoomText(account), note = isOut || isFull ? room : fullest ? std::format("{:.0f}%", fullest->used * 100) : "";
    return {icon::kUser, account.name, note.empty() ? "" : " · " + note, account.name + (room.empty() ? "" : ", " + room) + "\nThe account of Claude Code that the conversations of this project use. Click to go on with another one", isOut || isFull || (fullest && fullest->used >= 0.8)};
}

} // namespace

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
        DrawRouterModels(app, assistant, m_routerModel);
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

void AssistantView::DrawLimitCard(App& app, Assistant& assistant) {
    Conversation& tab = assistant.Active();
    if (tab.ProviderId() != "claude") {
        const Card card("##limit", ImGui::GetContentRegionAvail().x, color::kGold);
        const std::string key = tab.ProviderId() + "/" + assistant.shared.providerAccounts.Active(tab.ProviderId()).id;
        if (const AccountCeilings::Entry* kept = tab.IsAtCeiling() ? assistant.shared.ceilings.Find(key) : nullptr) {
            SayReached(tab.ProviderName(), kept->most, tab.CeilingUntil(app));
            Wrapped(kGoesOn, color::kMuted, metric::kSmallText);
            ImGui::Dummy({0, Px(2)});
            const PlanUsage& plan = assistant.planUse[key];
            const bool isKept = kept->read > plan.ReadAt();
            DrawRaise(app, key, isKept ? std::vector(kept->limits) : plan.Limits(), isKept ? kept->read : plan.ReadAt());
            if (TextButton(icon::kUsers, "Accounts")) OpenPage(app, assistant, Page::Accounts);
            return;
        }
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
    Account& used = tab.GoesOnWith();
    if (const double now = ImGui::GetTime(); now >= m_askOthersAt) { // to offer only those that have room
        m_askOthersAt = now + kAskOthersEvery;
        for (const auto& account : accounts.All())
            if (account->isOn && account.get() != &used) accounts.AskStatus(*account), accounts.AskUsage(*account);
    }
    const Card card("##limit", ImGui::GetContentRegionAvail().x, color::kGold);
    const bool isOut = tab.IsLoggedOut();
    if (isOut && used.isLoggingIn) {
        Wrapped("Finish the login of " + used.name + " in the window that opened.", color::kText);
        return void(DrawWaitingLogin(assistant, used));
    }
    const bool isHeld = tab.IsAtCeiling();
    const int64_t until = isHeld ? tab.CeilingUntil(app) : used.FullUntil(Now());
    const bool hasReturned = isOut ? used.state == Account::State::In : !until && used.limitsRead && !used.limits.empty();
    if (isOut) Wrapped(used.name + (hasReturned ? " is logged in again." : " is logged out."), color::kText);
    else if (isHeld && until) SayReached(used.name, used.ceiling, until);
    else Wrapped(used.name + (hasReturned ? " has room again." : " reached its limit" + (until ? " and starts again at " + ClockText(until) : "") + "."), color::kText);
    if (assistant.IsLookingForAccount()) return Wrapped("Looking for the account of yours whose week resets first...", color::kMuted, metric::kSmallText);
    std::vector<Account*> rested = accounts.WithRoom(used);
    const Account* best = accounts.NextAfter(used).account; // the one that the editor would take by itself
    std::ranges::stable_partition(rested, [&](const Account* account) { return account == best; });
    if (rested.empty()) {
        const int64_t first = accounts.FirstReturn();
        const auto owner = std::ranges::find_if(accounts.All(), [&](const auto& account) { return first && account->FullUntil(Now()) == first; });
        if (first && owner != accounts.All().end() && accounts.All().size() > 1) Wrapped("None of your accounts has room now. The first is " + (*owner)->name + ", at " + ClockText(first) + ".", color::kMuted, metric::kSmallText);
        Wrapped(isHeld ? kGoesOn : "Your message is kept here, and goes when you say so.", color::kMuted, metric::kSmallText);
    } else {
        Wrapped("Go on with another account of yours? The conversation goes with it, and your message is sent again.", color::kMuted, metric::kSmallText);
    }
    ImGui::Dummy({0, Px(2)});
    const bool asksLogin = isOut && !hasReturned;
    if (asksLogin && TextButton(icon::kLogIn, "Log in", true)) accounts.Login(used, true);
    const Account* chosen = nullptr;
    for (const Account* account : rested) {
        ImGui::PushID(account);
        const std::string room = RoomText(*account);
        if (TextButton(icon::kUser, ("Go on with " + account->name + (room.empty() ? "" : ", " + room)).c_str(), !isOut && account == rested.front())) chosen = account;
        ImGui::PopID();
    }
    if (isHeld) { // it goes on by itself as soon as it may
        DrawRaise(app, AccountCeilings::KeyOf(used), used.limits, used.usageRead);
    } else {
        if (TextButton(icon::kRefreshCw, "Try again with this one", hasReturned)) tab.Continue(app);
        ImGui::SameLine();
    }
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
    const std::string why = tab.ProviderId() == "claude" ? "It has settings of Claude Code or a list of steps, in .claude, .mcp.json or .nexteditor/steps.json, and those can start programs of this computer. Claude starts here only after your yes."
                                                         : std::format("{0} reads the files of this folder, and those can start programs of this computer. {0} starts here only after your yes.", tab.ProviderName());
    Wrapped(why, color::kMuted, metric::kSmallText);
    if (TextButton(icon::kCheck, "Yes, I trust it", true)) assistant.Trust(folder), assistant.wantsFocus = true;
}

void AssistantView::DrawStuckCard(Conversation& tab) {
    const Card card("##stuck", ImGui::GetContentRegionAvail().x, color::kRed);
    Wrapped("It stands still with work left. " + StuckText(tab), color::kText, metric::kSmallText);
    if (TextButton(icon::kPause, "Let it rest")) tab.LetRest();
    Tooltip("The editor leaves it alone until you write to it");
}

void AssistantView::DrawAgainCard(App& app, Conversation& tab) {
    const Card card("##again", ImGui::GetContentRegionAvail().x);
    Wrapped("The last message did not end well. It is kept, and can go again.", color::kMuted, metric::kSmallText);
    if (TextButton(icon::kRefreshCw, "Try again", true)) tab.Continue(app);
}

} // namespace next
