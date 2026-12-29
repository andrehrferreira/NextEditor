#include "agent/accounts_page.h"
#include "agent/assistant.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <optional>
#include <utility>

namespace next {
namespace {

constexpr float kBarHeight = 4;
constexpr double kNearlyFull = 0.8;
constexpr const char* kTerms = "https://www.anthropic.com/legal/consumer-terms";
constexpr const char* kLimits = "https://code.claude.com/docs/en/legal-and-compliance";
constexpr const char* kManyAccounts = "https://code.claude.com/docs/en/authentication#log-in-with-multiple-accounts";

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kSmallText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

} // namespace

std::string AccountStateText(const Account& account) {
    if (account.isLoggingIn) return "Finish the login in the window that opened";
    if (account.isLoggingOut) return "Logging out...";
    switch (account.state) {
    case Account::State::Unknown: return account.isAskingStatus ? "Asking Claude Code..." : "Not asked yet";
    case Account::State::Out: return "Not logged in";
    case Account::State::Failed: return account.detail;
    case Account::State::In: break;
    }
    return account.detail.empty() ? "Logged in" : account.detail;
}

void DrawLimit(const AccountLimit& limit, float width) {
    const bool isOver = limit.returns && limit.returns <= Now();
    const double used = isOver ? 0 : std::clamp(limit.used, 0.0, 1.0);
    const std::string name = LimitName(limit.kind), right = std::format("{:.0f}%", used * 100) + (limit.returns && !isOver ? ", starts again " + ClockText(limit.returns) : "");
    PushText(nullptr, metric::kTinyText);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetTextLineHeight(), bar = from.y + line + Px(3);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText(from, color::kMuted, name.c_str());
    draw->AddText({from.x + width - ImGui::CalcTextSize(right.c_str()).x, from.y}, color::kFaint, right.c_str());
    draw->AddRectFilled({from.x, bar}, {from.x + width, bar + Px(kBarHeight)}, color::kLine, Px(2));
    const ImU32 tint = used >= 1 ? color::kRed : used >= kNearlyFull ? color::kGold : color::kBlue;
    if (used > 0) draw->AddRectFilled({from.x, bar}, {from.x + std::max(Px(kBarHeight), width * static_cast<float>(used)), bar + Px(kBarHeight)}, tint, Px(2));
    ImGui::PopFont();
    ImGui::Dummy({width, line + Px(3 + kBarHeight + 3)});
}

bool DrawWaitingLogin(Assistant& assistant, Account& account) {
    if (TextButton(icon::kRefreshCw, "Open again")) assistant.shared.accounts.Login(account, true);
    Tooltip("Ends the login that waits and opens its page in the browser once more");
    ImGui::SameLine();
    const bool isCanceled = TextButton(icon::kX, "Cancel");
    Tooltip(account.isNew ? "Ends the login and takes this new account out of the list" : "Ends the login. The account stays as it was");
    if (isCanceled) assistant.shared.accounts.CancelLogin(account), assistant.shared.hasChanged = true;
    return isCanceled;
}

bool DrawAutomatic(Assistant& assistant, const char* label) {
    Accounts& accounts = assistant.shared.accounts;
    bool hasChanged = Checkbox("##automatic", &accounts.isAutomatic);
    NameItem(label);
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    Wrapped(label, color::kText);
    if (ImGui::IsItemClicked()) accounts.isAutomatic = !accounts.isAutomatic, hasChanged = true;
    Wrapped("Only accounts that are yours. The text of the conversation goes along, also to an account of another organization. Anthropic does not confirm that a program may change between subscriptions.", color::kFaint, metric::kTinyText);
    PushText(nullptr, metric::kTinyText);
    ImGui::TextLinkOpenURL("What Anthropic says about limits", kLimits);
    ImGui::PopFont();
    ImGui::EndGroup();
    assistant.shared.hasChanged |= hasChanged;
    return hasChanged;
}

void AccountsPage::Open(Assistant& assistant) {
    m_problem.clear(), m_isRenaming = m_isLeaving = false;
    Accounts& accounts = assistant.shared.accounts;
    for (const auto& account : accounts.All()) accounts.AskStatus(*account), accounts.AskUsage(*account);
    if (!m_agyAskingUsage) {
        m_agyUsageBuffer.clear();
        m_agyAskingUsage = AgyLink::AskUsage(m_agyUsage, assistant.shared.AgyOfTheDefaultAccount());
    }
}

void AccountsPage::UpdateAntigravity(Assistant& assistant) {
    if (!m_agyAskingUsage) return;
    const bool isAlive = m_agyUsage.IsRunning();
    for (const std::string& line : m_agyUsage.ReadLines()) m_agyUsageBuffer += line + "\n";
    if (!isAlive && !m_agyUsage.IsRunning()) {
        m_agyAskingUsage = false;
        const auto parsed = AgyLink::ParseUsage(m_agyUsageBuffer);
        if (!parsed.empty()) assistant.shared.agyLimits = parsed, assistant.shared.agyUsageRead = Now();
    }
}

void AccountsPage::DrawAntigravity(App& app, Assistant& assistant) {
    if (assistant.shared.agyProgram.empty()) return;
    UpdateAntigravity(assistant);
    if (m_agyAskingUsage) app.host.Wake();
    ImGui::SeparatorText("Antigravity");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(10)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kCorner));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
    ImGui::BeginChild("##agy_account", {0, 0}, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    PushText(GetFonts().bold, metric::kText);
    Tinted("Antigravity CLI", color::kText);
    ImGui::PopFont();
    const float width = ImGui::GetContentRegionAvail().x;
    const auto& limits = assistant.shared.agyLimits;
    const int64_t usageRead = assistant.shared.agyUsageRead;
    const std::string why = assistant.shared.WhyNoAgyCommands();
    if (!why.empty()) {
        Wrapped("The quota is told " + why + ".", color::kFaint, metric::kTinyText);
    } else if (m_agyAskingUsage) {
        Wrapped("Reading quota usage...", color::kFaint, metric::kTinyText);
    } else if (limits.empty()) {
        Wrapped("No quota information yet.", color::kFaint, metric::kTinyText);
    } else {
        for (const AgyUsageLimit& limit : limits) {
            if (limit.disabled) continue;
            DrawLimit({limit.group + " - " + limit.window, limit.used, limit.returns}, width);
            if (limit.used >= 1.0) {
                const std::string text = limit.returns ? "Limit reached; resets at " + ClockText(limit.returns) + "." : "Limit reached.";
                Wrapped(text, color::kGold, metric::kTinyText);
            }
        }
        if (usageRead) Wrapped(Now() - usageRead < 60 ? "Read now" : "Read " + AgoText(usageRead) + " ago", color::kFaint, metric::kTinyText);
    }
    ImGui::Dummy({0, Px(2)});
    if (why.empty() && TextButton(icon::kRefreshCw, "Refresh")) {
        m_agyUsageBuffer.clear();
        m_agyAskingUsage = AgyLink::AskUsage(m_agyUsage, assistant.shared.AgyOfTheDefaultAccount());
    }
    if (why.empty()) ImGui::SameLine();
    const ProviderSpec& spec = *assistant.shared.FindProvider("antigravity");
    const std::filesystem::path folder = assistant.shared.providerAccounts.ActiveFolder(spec.id);
    if (TextButton(icon::kLogIn, "Log in")) OpenProviderLogin(m_providerLogin, spec, folder, true);
    ImGui::SameLine();
    if (TextButton(icon::kLogOut, "Log out")) OpenProviderLogin(m_providerLogin, spec, folder, false);
    ImGui::EndChild();
}

void AccountsPage::DrawName(Assistant& assistant, Account& account) {
    if (m_isRenaming && m_renamed == account.Id()) {
        const FieldRow field;
        ImGui::SetNextItemWidth(-Px(1));
        if (std::exchange(m_wantsName, false)) ImGui::SetKeyboardFocusHere();
        const bool ends = ImGui::InputText("##name", &m_name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) return void(m_isRenaming = false);
        if (!ends && !ImGui::IsItemDeactivated()) return;
        if (!m_name.empty()) account.name = m_name, assistant.shared.hasChanged = true;
        m_isRenaming = false;
        return;
    }
    const bool isUsed = &account == &assistant.shared.accounts.InUse();
    PushText(GetFonts().bold, metric::kText);
    Tinted(account.name.c_str(), account.isOn || isUsed ? color::kText : color::kFaint);
    ImGui::PopFont();
    if (!isUsed) return;
    ImGui::SameLine(0, Px(metric::kMargin));
    PushText(nullptr, metric::kTinyText);
    const ImVec2 size = ImGui::CalcTextSize("In use"), from = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled({from.x, from.y}, {from.x + size.x + Px(10), from.y + size.y + Px(3)}, IM_COL32(217, 119, 87, 60), Px(metric::kSmallCorner));
    ImGui::GetWindowDrawList()->AddText({from.x + Px(5), from.y + Px(1)}, IM_COL32(240, 160, 130, 255), "In use");
    ImGui::PopFont();
    ImGui::Dummy({size.x + Px(10), size.y});
}

void AccountsPage::DrawButtons(App& app, Assistant& assistant, Account& account, size_t index) {
    Accounts& accounts = assistant.shared.accounts;
    const bool isUsed = &account == &accounts.InUse();
    if (m_isLeaving && m_leaving == account.Id()) {
        Wrapped("Log out of " + account.name + "? Its conversations stay on this computer.", color::kGold);
        if (TextButton(icon::kLogOut, "Log out")) accounts.Login(account, false), m_isLeaving = false;
        ImGui::SameLine();
        if (TextButton(icon::kX, "Cancel")) m_isLeaving = false;
        return;
    }
    if (account.isLoggingIn) {
        if (DrawWaitingLogin(assistant, account)) return;
        ImGui::SameLine();
    } else if (account.state != Account::State::In) {
        if (TextButton(icon::kLogIn, "Log in", account.state == Account::State::Out)) accounts.Login(account, true);
        Tooltip("Opens the login of Claude Code itself, in a window of its own. The editor never sees the password or the key");
        ImGui::SameLine();
    }
    if (!isUsed && !account.isLoggingIn && account.state != Account::State::Out) {
        if (TextButton(icon::kCheck, "Use this one", account.state == Account::State::In)) assistant.UseAccount(app, account, false);
        ImGui::SameLine();
    }
    if (IconButton("more", icon::kEllipsis, ("More about " + account.name).c_str())) ImGui::OpenPopup("##more");
    if (!BeginMenuPopup("##more")) return;
    if (MenuEntry("Rename", icon::kPencil)) m_isRenaming = m_wantsName = true, m_renamed = account.Id(), m_name = account.name;
    if (MenuEntry("Look again", icon::kRefreshCw)) accounts.AskStatus(account), accounts.AskUsage(account);
    if (account.service.empty() && MenuEntry(account.isOn ? "Do not go on with it when a limit ends" : "Go on with it when a limit ends", account.isOn ? icon::kEyeOff : icon::kEye)) account.isOn = !account.isOn, assistant.shared.hasChanged = true;
    if (MenuEntry("Move up", icon::kArrowUp, nullptr, false, index > 0)) accounts.Move(index, index - 1), assistant.shared.hasChanged = true;
    if (MenuEntry("Move down", icon::kArrowDown, nullptr, false, index + 1 < accounts.All().size())) accounts.Move(index, index + 1), assistant.shared.hasChanged = true;
    ImGui::Separator();
    if (account.state == Account::State::In && account.service.empty() && MenuEntry("Log out...", icon::kLogOut)) m_isLeaving = true, m_leaving = account.Id();
    if (account.state != Account::State::In && !account.isLoggingIn && MenuEntry("Log in again...", icon::kLogIn)) accounts.Login(account, true);
    if (MenuEntry("Open its folder", icon::kFolderOpen)) app.host.OpenFolder(accounts.FolderOf(account));
    const bool canForget = accounts.All().size() > 1 && !isUsed;
    if (MenuEntry("Take it out of this list", icon::kX, nullptr, false, canForget)) accounts.Forget(account), assistant.shared.hasChanged = true;
    Tooltip("The login and the folder stay as they are");
    ImGui::EndPopup();
}

void AccountsPage::DrawOne(App& app, Assistant& assistant, size_t index) {
    Account& account = *assistant.shared.accounts.All()[index];
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(10)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kCorner));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
    ImGui::BeginChild("##account", {0, 0}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    DrawName(assistant, account);
    const bool isOut = account.state == Account::State::Out || account.state == Account::State::Failed;
    Wrapped(AccountStateText(account), account.isLoggingIn ? color::kBlue : isOut ? color::kGold : color::kMuted);
    if (account.isLoggingIn || account.isLoggingOut) app.host.Wake();
    if (!account.service.empty()) Wrapped("Paid from the credit there. The model is chosen in the account of a conversation", color::kFaint, metric::kTinyText);
    if (account.state == Account::State::In && account.service.empty()) {
        ImGui::Dummy({0, Px(2)});
        for (const AccountLimit& limit : account.limits) DrawLimit(limit, ImGui::GetContentRegionAvail().x);
        if (account.isAskingUsage) Wrapped("Asking for the limits...", color::kFaint, metric::kTinyText);
        else if (account.limits.empty()) Wrapped("Claude Code did not tell the limits of this account", color::kFaint, metric::kTinyText);
        else if (account.limitsRead) Wrapped(Now() - account.limitsRead < 60 ? "Read now" : "Read " + AgoText(account.limitsRead) + " ago", color::kFaint, metric::kTinyText);
    }
    ImGui::Dummy({0, Px(2)});
    DrawButtons(app, assistant, account, index); // the last, since it can take the account out of the list
    ImGui::EndChild();
}

void AccountsPage::DrawOffers(App&, Assistant& assistant) {
    Accounts& accounts = assistant.shared.accounts;
    const std::vector<std::filesystem::path> offers = accounts.Offers();
    if (offers.empty()) return;
    ImGui::SeparatorText("Found on this computer");
    std::optional<std::filesystem::path> added;
    for (const std::filesystem::path& folder : offers) {
        const std::string name = PathText(folder.filename());
        ImGui::PushID(name.c_str());
        ImGui::AlignTextToFramePadding();
        ClippedText(Labeled(icon::kUser, name).c_str(), ImGui::GetContentRegionAvail().x - Px(80), color::kText);
        ImGui::SameLine();
        AlignRight(Px(64));
        if (TextButton(icon::kPlus, "Add", false, Px(64))) added = folder;
        ImGui::PopID();
    }
    if (offers.size() > 1 && TextButton(icon::kPlus, "Add all of them"))
        for (const std::filesystem::path& folder : offers) accounts.Add(folder, ""), accounts.AskStatus(*accounts.All().back()), accounts.AskUsage(*accounts.All().back());
    else if (added) accounts.Add(*added, ""), accounts.AskStatus(*accounts.All().back()), accounts.AskUsage(*accounts.All().back());
    else return;
    assistant.shared.hasChanged = true;
}

void AccountsPage::DrawNew(App&, Assistant& assistant) {
    ImGui::SeparatorText("Another account");
    const FieldRow field;
    ImGui::SetNextItemWidth(-Px(132));
    const bool enters = ImGui::InputTextWithHint("##new", "A name for it, such as work", &m_new, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(m_new.empty());
    if (TextButton(icon::kLogIn, "Add and log in", false, Px(124)) || enters) {
        Accounts& accounts = assistant.shared.accounts;
        m_problem = accounts.AddNew(m_new);
        if (m_problem.empty()) accounts.Login(*accounts.All().back(), true), m_new.clear(), assistant.shared.hasChanged = true;
    }
    ImGui::EndDisabled();
    if (!m_problem.empty()) Wrapped(m_problem, color::kRed);
}

void AccountsPage::DrawOtherProviders(App&, Assistant& assistant) {
    for (const ProviderSpec& spec : assistant.shared.providers) {
        if (spec.id == "claude" || spec.program.empty()) continue;
        ImGui::PushID(spec.id.c_str());
        ImGui::SeparatorText(spec.name.c_str());
        ProviderAccounts& store = assistant.shared.providerAccounts;
        const std::vector<ProviderAccount> list = store.List(spec.id);
        const std::string activeId = store.Active(spec.id).id;
        for (const ProviderAccount& acc : list) {
            ImGui::PushID(acc.id.c_str());
            const bool isUsed = acc.id == activeId;
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(8)));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kCorner));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
            ImGui::BeginChild("##prov_acc", {0, 0}, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(2);
            PushText(GetFonts().bold, metric::kText);
            Tinted(acc.name.c_str(), color::kText);
            ImGui::PopFont();
            if (isUsed) {
                ImGui::SameLine();
                Tinted("(active)", color::kBlue);
            }
            if (!acc.folder.empty()) Wrapped(PathText(acc.folder), color::kFaint, metric::kTinyText);
            else Wrapped("Default CLI folder", color::kFaint, metric::kTinyText);
            if (!isUsed && TextButton(icon::kCheck, "Use")) {
                store.Use(spec.id, acc.id);
                assistant.shared.hasChanged = true;
            }
            if (!isUsed) ImGui::SameLine();
            if (TextButton(icon::kLogIn, "Log in")) OpenProviderLogin(m_providerLogin, spec, acc.folder, true);
            if (!acc.id.empty()) {
                ImGui::SameLine();
                if (TextButton(icon::kTrash2, "Remove")) {
                    store.Forget(spec.id, acc.id);
                    assistant.shared.hasChanged = true;
                }
            }
            ImGui::EndChild();
            ImGui::PopID();
        }
        std::string& draftName = m_providerNew[spec.id];
        const FieldRow field;
        ImGui::SetNextItemWidth(-Px(116));
        const bool enters = ImGui::InputTextWithHint("##new_prov", "New isolated account name", &draftName, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        ImGui::BeginDisabled(draftName.empty());
        if (TextButton(icon::kPlus, "Add", false, Px(108)) || enters) {
            std::string problem = store.AddNew(spec.id, draftName);
            m_providerProblem[spec.id] = problem;
            if (problem.empty()) {
                OpenProviderLogin(m_providerLogin, spec, store.ActiveFolder(spec.id), true);
                draftName.clear();
                assistant.shared.hasChanged = true;
            }
        }
        ImGui::EndDisabled();
        if (const std::string& prob = m_providerProblem[spec.id]; !prob.empty()) Wrapped(prob, color::kRed);
        ImGui::PopID();
    }
}

void AccountsPage::Draw(App& app, Assistant& assistant) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##accounts", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(6), Px(6)));
    Wrapped("All the conversations use one account. When you choose another, they go on with it and keep what was said.", color::kMuted);
    DrawAutomatic(assistant, "Go on with another account when this one reaches its limit");
    ImGui::Dummy({0, Px(2)});
    for (size_t i = 0; i < assistant.shared.accounts.All().size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        DrawOne(app, assistant, i);
        ImGui::PopID();
    }
    DrawOffers(app, assistant);
    DrawNew(app, assistant);
    DrawAntigravity(app, assistant);
    DrawOtherProviders(app, assistant);
    ImGui::Dummy({0, Px(metric::kMargin)});
    Wrapped("Use only accounts that are yours. Anthropic does not allow an account to be shared with another person, and the limits of a member of a team are of that member.", color::kFaint, metric::kTinyText);
    PushText(nullptr, metric::kTinyText);
    ImGui::TextLinkOpenURL("Terms of Anthropic", kTerms);
    ImGui::SameLine();
    ImGui::TextLinkOpenURL("Several accounts in Claude Code", kManyAccounts);
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

} // namespace next
