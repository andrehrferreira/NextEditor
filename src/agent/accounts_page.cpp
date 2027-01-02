#include "agent/accounts_page.h"
#include "agent/assistant.h"
#include "agent/logo.h"
#include "agent/model_menu.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <format>
#include <functional>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <optional>
#include <utility>

namespace next {
namespace {

constexpr float kBarHeight = 5;
constexpr double kNearlyFull = 0.8;
/// A card is not made narrower than this to put one more in the row.
constexpr float kLeastCard = 280;
constexpr int kMostInRow = 3;
/// What a card takes before its inside was drawn once.
constexpr float kFirstHeight = 160;
constexpr float kLogoTile = 34, kLogo = 20;
/// The buttons above have only their icons in a panel that is narrower.
constexpr float kNarrow = 360;
constexpr const char* kTerms = "https://www.anthropic.com/legal/consumer-terms";
constexpr const char* kLimits = "https://code.claude.com/docs/en/legal-and-compliance";
constexpr const char* kManyAccounts = "https://code.claude.com/docs/en/authentication#log-in-with-multiple-accounts";
constexpr const char* kAboutAutomatic = "Only accounts that are yours. The text of the conversation goes along, also to an account of another organization. Anthropic does not confirm that a program may change between subscriptions.";
constexpr const char* kOnlyPerson = "Only the person changes this, and an agent uses the mouse or the keys of this window now";
constexpr const char* kAboutCeiling = "At this part of the week the editor stops using the account, until the next week begins. 100 is no limit";
constexpr float kCeilingField = 44, kMark = 2, kMarkOver = 3;
constexpr double kLeastRaise = 5, kRaiseStep = 10;
constexpr const char* kFolderStays = "The login and the folder stay as they are";

void Wrapped(const std::string& text, ImU32 tint, float size = metric::kSmallText) {
    PushText(nullptr, size);
    ImGui::PushTextWrapPos(0);
    Tinted(text.c_str(), tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

/// The same with its words as its name, for a check and for an agent that looks at the window.
void Said(const std::string& text, ImU32 tint, float size = metric::kSmallText) {
    ImGui::BeginGroup();
    Wrapped(text, tint, size);
    ImGui::EndGroup();
    NameItem(text);
}

ImU32 Faded(ImU32 tint, unsigned alpha) { return (tint & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT); }

/// "5 h", "Week", or the model that a limit of the week is for.
std::string ShortLimitName(const std::string& kind) {
    if (kind == "five_hour") return "5 h";
    std::string name = LimitName(kind);
    const size_t comma = name.find(", ");
    if (comma == std::string::npos) return name;
    name.erase(0, comma + 2);
    if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

std::string ReadText(int64_t time) {
    if (Now() - time < 60) return "Read now";
    std::string ago = AgoText(time);
    if (ago.back() == 'm') ago.replace(ago.size() - 1, 1, " min");
    return "Read " + ago + " ago";
}

void AddLine(std::string& text, std::string_view line) {
    if (!line.empty()) text += (text.empty() ? "" : "\n") + std::string(line);
}

/// The logo in the middle of a dark tile.
void DrawLogo(ImVec2 from, const char* logo, ImU32 tint) {
    const float side = Px(kLogoTile), size = Px(kLogo) * metric::kLine / metric::kIcon;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + side, from.y + side}, color::kBackground, Px(metric::kLargeCorner));
    unsigned letter = 0;
    ImTextCharFromUtf8(&letter, logo, nullptr);
    const ImFontGlyph* glyph = GetFonts().body->GetFontBaked(size)->FindGlyph(static_cast<ImWchar>(letter));
    GetFonts().body->RenderChar(draw, size, {from.x + (side - glyph->X0 - glyph->X1) / 2, from.y + (side - glyph->Y0 - glyph->Y1) / 2}, tint, static_cast<ImWchar>(letter));
}

void SectionTitle(const char* title, const std::string& about, const char* tooltip = nullptr) {
    ImGui::Dummy({0, Px(metric::kGap)});
    ImGui::BeginGroup();
    PushText(GetFonts().bold, metric::kText);
    Tinted(title, color::kMuted);
    ImGui::PopFont();
    ImGui::SameLine(0, Px(metric::kMargin));
    ClippedText(about.c_str(), ImGui::GetContentRegionAvail().x, color::kFaint);
    ImGui::EndGroup();
    if (tooltip) Tooltip(tooltip);
}

/// The top of a card.
struct Head {
    const char* logo = icon::kBot;
    ImU32 tint = color::kText;
    std::string name;
    ImU32 nameTint = color::kText;
    bool isUsed = false;
    bool isOut = false;
    /// The line below the name, such as the plan.
    std::string below;
    /// The rest that is known, in the tooltip.
    std::string about;
};

float ChipWidth(const char* text) { return ImGui::CalcTextSize(text).x + Px(12); }

void DrawChip(const char* text, ImU32 tint, float line) {
    const ImVec2 at = ImGui::GetCursorScreenPos(), size = {ChipWidth(text), ImGui::GetTextLineHeight() + Px(2)};
    const ImVec2 from = {at.x, at.y + ImFloor((line - size.y) / 2)};
    ImGui::GetWindowDrawList()->AddRectFilled(from, {from.x + size.x, from.y + size.y}, Faded(tint, 38), Px(metric::kSmallCorner));
    ImGui::GetWindowDrawList()->AddText({from.x + Px(6), from.y + Px(1)}, tint, text);
    ImGui::Dummy({size.x, line});
}

/// With `drawField` the name is being written.
void DrawHead(const Head& head, const std::function<void()>& drawField = {}) {
    const ImVec2 at = ImGui::GetCursorPos();
    DrawLogo(ImGui::GetCursorScreenPos(), head.logo, head.tint);
    const float left = at.x + Px(kLogoTile + 10), room = ImGui::GetWindowWidth() - left - Px(metric::kWideMargin + metric::kAction + metric::kGap);
    if (drawField) {
        ImGui::SetCursorPos({left, at.y + Px((kLogoTile - metric::kField) / 2)});
        ImGui::SetNextItemWidth(room);
        drawField();
    } else {
        PushText(nullptr, metric::kTinyText);
        const float gap = Px(6), chips = (head.isUsed ? ChipWidth("In use") + gap : 0) + (head.isOut ? ChipWidth("Logged out") + gap : 0);
        ImGui::PopFont();
        ImGui::SetCursorPos({left, at.y - Px(1)});
        PushText(GetFonts().bold, metric::kText);
        const float line = ImGui::GetTextLineHeight();
        ClippedText(head.name.c_str(), std::max(Px(40), room - chips), head.nameTint);
        ImGui::PopFont();
        PushText(nullptr, metric::kTinyText);
        if (head.isUsed) ImGui::SameLine(0, gap), DrawChip("In use", color::kBlue, line);
        if (head.isOut) ImGui::SameLine(0, gap), DrawChip("Logged out", color::kGold, line);
        ImGui::PopFont();
        ImGui::SetCursorPos({left, at.y + Px(17)});
        PushText(nullptr, metric::kSmallText);
        ClippedText(head.below.c_str(), room, color::kMuted);
        ImGui::PopFont();
        ImGui::SetCursorPos(at);
        ImGui::Dummy({left + room - at.x, Px(kLogoTile)});
        if (!head.about.empty()) Tooltip(head.about.c_str());
    }
    ImGui::SetCursorPos({at.x, at.y + Px(kLogoTile + 10)});
}

float ButtonWidth(const char* icon, const char* text) { return ImGui::CalcTextSize((*icon ? Labeled(icon, text) : text).c_str()).x + 2 * Px(metric::kMargin); }

/// Puts the cursor where the "..." of a card is. It is drawn last, since what is in it can take the account away.
void GoToMenu() { ImGui::SetCursorPos({ImGui::GetWindowWidth() - Px(metric::kWideMargin + metric::kAction), Px(metric::kWideMargin)}); }

/// A button at the bottom of a card, with an edge as the card has.
bool CardButton(const char* text, bool primary = false) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    const bool isPressed = TextButton("", text, primary, ButtonWidth("", text) + Px(metric::kMargin));
    ImGui::PopStyleVar();
    return isPressed;
}
float CardButtonWidth(const char* text) { return ButtonWidth("", text) + Px(metric::kMargin); }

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

// ─── How much of the week the person allows ─────────────────────────────────

namespace {

/// A ceiling counts this limit: a week of the models, and not one of something else.
bool IsHeldByCeiling(const AccountLimit& limit) { return CeilingUntil({{limit.kind, 1, 0}}, 1, "", Now()) > 0; }

bool IsOnlyPerson(const App& app) { return IsAgentInput() || app.board.IsDriven(); }

} // namespace

std::string FullText(const Account& account) {
    const int64_t until = account.FullUntil(Now());
    if (!until) return "";
    return (account.LimitUntil(Now()) ? "full" : std::format("at your {}%", account.ceiling)) + " until " + ClockText(until);
}

std::string SetCeiling(App& app, const std::string& key, int percent, const std::vector<AccountLimit>& limits, int64_t read) {
    return IsOnlyPerson(app) ? kOnlyPerson : app.chat.shared.ceilings.Set(key, percent, limits, read);
}

void DrawRaise(App& app, const std::string& key, const std::vector<AccountLimit>& limits, int64_t read) {
    double most = app.chat.shared.ceilings.Of(key);
    for (const AccountLimit& limit : limits)
        if (IsHeldByCeiling(limit) && (!limit.returns || limit.returns > Now())) most = std::max(most, limit.used * 100);
    if (most >= kNoCeiling) return; // only the next week helps
    const int next = std::min(kNoCeiling, static_cast<int>(std::ceil((most + kLeastRaise) / kRaiseStep) * kRaiseStep));
    const bool isOnlyPerson = IsOnlyPerson(app);
    ImGui::BeginDisabled(isOnlyPerson);
    if (TextButton(icon::kArrowUp, std::format("Raise to {}%", next).c_str()))
        if (const std::string problem = SetCeiling(app, key, next, limits, read); !problem.empty()) app.Log(LogLevel::Error, "Agent", problem);
    ImGui::EndDisabled();
    Tooltip(isOnlyPerson ? kOnlyPerson : "How much of the week the editor may use of this account. The work goes on at once");
    ImGui::SameLine();
}

void AccountsPage::DrawCeiling(App& app, const std::string& key, const std::string& name, const std::vector<AccountLimit>& limits, int64_t read) {
    const int most = app.chat.shared.ceilings.Of(key);
    const bool isLimited = most < kNoCeiling, isOnlyPerson = IsOnlyPerson(app);
    ImGui::PushID("ceiling");
    PushText(nullptr, metric::kSmallText);
    const float gap = Px(6), field = Px(kCeilingField), room = ImGui::GetContentRegionAvail().x;
    const bool isShort = ImGui::CalcTextSize("Uses up to").x + ImGui::CalcTextSize("% of the week").x + field + 2 * gap > room;
    ImGui::AlignTextToFramePadding();
    Tinted(isShort ? "Up to" : "Uses up to", color::kMuted);
    ImGui::SameLine(0, gap);
    std::string text = m_ceilingOf == key ? m_ceiling : std::to_string(most);
    ImGui::SetNextItemWidth(field);
    ImGui::BeginDisabled(isOnlyPerson);
    ImGui::InputText("##most", &text, ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll);
    ImGui::EndDisabled();
    const bool isActive = ImGui::IsItemActive(), isWritten = ImGui::IsItemDeactivatedAfterEdit();
    NameItem("Part of the week of " + name); // before the tooltip, whose text is an item too
    Tooltip(isOnlyPerson ? kOnlyPerson : kAboutCeiling);
    if (isActive) m_ceilingOf = key, m_ceiling = text;
    else if (m_ceilingOf == key) m_ceilingOf.clear();
    if (isWritten) {
        int percent = kNoCeiling;
        const char* const end = text.data() + text.size();
        const bool isNumber = text.empty() || std::from_chars(text.data(), end, percent).ptr == end;
        percent = std::clamp(percent, 1, kNoCeiling);
        if (isNumber && percent != most) m_ceilingProblem = SetCeiling(app, key, percent, limits, read), m_ceilingFailed = key;
    }
    ImGui::SameLine(0, gap);
    Tinted(isShort ? "% a week" : "% of the week", color::kMuted);
    ImGui::PopFont();
    if (m_ceilingFailed == key && !m_ceilingProblem.empty()) Wrapped(m_ceilingProblem, color::kGold);
    if (isLimited) {
        const int64_t until = CeilingUntil(limits, most, "", Now());
        if (std::ranges::none_of(limits, IsHeldByCeiling)) Said("This holds nothing until the service tells how much of the week is used.", color::kGold);
        else if (until) Said("Reached. It opens again at " + ClockText(until) + ".", color::kGold);
        Said("Everybody who uses the account counts.", color::kFaint, metric::kTinyText);
    }
    ImGui::PopID();
}

/// The limits of an account, one in each row: the name, a line that fills, how much, and when it starts again. A mark on a week is the part that the
/// person allows.
void DrawLimits(const std::vector<AccountLimit>& limits, int ceiling = kNoCeiling) {
    struct Row {
        std::string name, used, returns;
        float share, most;
    };
    PushText(nullptr, metric::kSmallText);
    std::vector<Row> rows;
    const float width = ImGui::GetContentRegionAvail().x, gap = Px(metric::kMargin);
    float names = Px(42), times = 0;
    for (const AccountLimit& limit : limits) {
        const bool isOver = limit.returns && limit.returns <= Now();
        const double used = isOver ? 0 : std::clamp(limit.used, 0.0, 1.0);
        rows.push_back({ShortLimitName(limit.kind), std::format("{:.0f}%", used * 100), limit.returns && !isOver ? ClockText(limit.returns) : "", static_cast<float>(used), IsHeldByCeiling(limit) ? static_cast<float>(ceiling) / kNoCeiling : 1.0f});
        names = std::max(names, ImGui::CalcTextSize(rows.back().name.c_str()).x);
        times = std::max(times, ImGui::CalcTextSize(rows.back().returns.c_str()).x);
    }
    names = std::min(names, width * 0.4f);
    if (times > 0) times = std::max(times, Px(62)) + gap;
    const float percent = Px(34), line = std::max(Px(20), width - names - percent - times - 2 * gap), row = Px(metric::kRow);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& each = rows[i];
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const float text = from.y + ImFloor((row - ImGui::GetTextLineHeight()) / 2), bar = from.y + ImFloor((row - Px(kBarHeight)) / 2), start = from.x + names + gap;
        const ImVec2 size = ImGui::CalcTextSize(each.name.c_str());
        ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
        ImGui::RenderTextEllipsis(draw, {from.x, text}, {from.x + names, text + size.y}, from.x + names, each.name.c_str(), nullptr, &size);
        ImGui::PopStyleColor();
        draw->AddRectFilled({start, bar}, {start + line, bar + Px(kBarHeight)}, color::kLine, Px(kBarHeight / 2));
        const bool isHeld = each.most < 1;
        const ImU32 tint = each.share >= each.most ? color::kRed : each.share >= each.most * kNearlyFull ? color::kGold : color::kBlue;
        if (each.share > 0) draw->AddRectFilled({start, bar}, {start + std::max(Px(kBarHeight), line * each.share), bar + Px(kBarHeight)}, tint, Px(kBarHeight / 2));
        if (isHeld) draw->AddRectFilled({start + ImFloor(line * each.most) - Px(kMark) / 2, bar - Px(kMarkOver)}, {start + ImFloor(line * each.most) + Px(kMark) / 2, bar + Px(kBarHeight + kMarkOver)}, color::kText);
        PushText(GetFonts().bold, metric::kSmallText);
        draw->AddText({start + line + gap + percent - ImGui::CalcTextSize(each.used.c_str()).x, text}, color::kText, each.used.c_str());
        ImGui::PopFont();
        draw->AddText({from.x + width - ImGui::CalcTextSize(each.returns.c_str()).x, text}, color::kFaint, each.returns.c_str());
        ImGui::Dummy({width, row});
        Tooltip((LimitName(limits[i].kind) + ": " + (each.share >= 1 ? "the limit is reached" : each.used + " used" + (isHeld ? std::format(" of the {}% that you allow", ceiling) : "")) + (each.returns.empty() ? "" : ", starts again " + each.returns)).c_str());
    }
    ImGui::PopStyleVar();
    ImGui::PopFont();
}

void DrawPlanUse(const PlanUsage& usage, const std::vector<AccountLimit>& limits, int ceiling) {
    DrawLimits(limits, ceiling);
    if (usage.IsAsking() && limits.empty()) Wrapped("Asking for the limits...", color::kFaint);
    else if (!usage.IsAsking() && !usage.Problem().empty()) Wrapped(usage.Problem(), color::kFaint);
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
    Wrapped(kAboutAutomatic, color::kFaint, metric::kTinyText);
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
    AskAntigravity(assistant);
}

void AccountsPage::ReadAgain(Assistant& assistant) {
    for (const auto& account : assistant.shared.accounts.All()) account->isLoginLost = false; // a login made outside the editor counts
    Open(assistant);
    m_seen = -2; // and the other ones ask as they do when the page opens
}

void AccountsPage::StartNextAgyUsage(Assistant& assistant) {
    while (!m_agyUsage.isAsking && !m_agyUsageQueue.empty()) {
        const std::string id = m_agyUsageQueue.front();
        m_agyUsageQueue.erase(m_agyUsageQueue.begin());
        std::filesystem::path folder;
        bool exists = id.empty();
        if (!id.empty()) {
            for (const ProviderAccount& account : assistant.shared.providerAccounts.List("antigravity")) {
                if (account.id == id) {
                    folder = account.folder;
                    exists = true;
                    break;
                }
            }
        }
        if (!exists) continue;
        if (!id.empty() && !AgyLink::HasSavedSecretFor(id)) continue;
        if (AgyLink::HasSavedSecretFor(id)) AgyLink::ActivateSecretFor(id);
        m_agyUsage.accountId = id;
        m_agyUsage.buffer.clear();
        m_agyUsage.isAsking = AgyLink::AskUsage(m_agyUsage.process, assistant.shared.agyProgram, folder);
    }
    if (!m_agyUsage.isAsking && m_agyUsageQueue.empty() && m_agySavedBeforeRefresh) {
        AgyLink::WriteActiveSecret(*m_agySavedBeforeRefresh);
        m_agySavedBeforeRefresh.reset();
    }
}

void AccountsPage::AskAntigravity(Assistant& assistant, const std::string& onlyId, bool onlyOne) {
    if (assistant.shared.agyProgram.empty()) return;
    const std::string activeId = assistant.shared.providerAccounts.Active("antigravity").id;
    // Preserve the current default account token before any account swap occurs.
    if (!AgyLink::HasSavedSecretFor("") && activeId.empty())
        AgyLink::SaveActiveSecretFor("");

    const auto enqueue = [&](const std::string& id) {
        if (m_agyUsage.isAsking && m_agyUsage.accountId == id) return;
        if (std::ranges::find(m_agyUsageQueue, id) == m_agyUsageQueue.end()) m_agyUsageQueue.push_back(id);
    };
    if (onlyOne) {
        enqueue(onlyId);
    } else {
        if (activeId.empty() || AgyLink::HasSavedSecretFor("")) enqueue("");
        for (const ProviderAccount& account : assistant.shared.providerAccounts.List("antigravity"))
            if (AgyLink::HasSavedSecretFor(account.id)) enqueue(account.id);
    }
    if (!m_agyUsage.isAsking && !m_agyUsageQueue.empty()) {
        if (!m_agySavedBeforeRefresh) m_agySavedBeforeRefresh = AgyLink::ReadActiveSecret();
        StartNextAgyUsage(assistant);
    }
}

void AccountsPage::UpdateAntigravity(Assistant& assistant) {
    if (m_providerLoginRunning && !m_providerLogin.IsRunning()) {
        m_providerLoginRunning = false;
        if (m_providerLoginIsLogin) {
            AgyLink::SaveActiveSecretFor(m_providerLoginAccountId);
            AskAntigravity(assistant, m_providerLoginAccountId, true);
        } else {
            AgyLink::ForgetSecretFor(m_providerLoginAccountId);
            assistant.shared.agyLimitsByAccount.erase(m_providerLoginAccountId);
            assistant.shared.agyUsageReadByAccount.erase(m_providerLoginAccountId);
            if (m_providerLoginAccountId.empty()) assistant.shared.agyLimits.clear(), assistant.shared.agyUsageRead = 0;
        }
    }
    if (!m_agyUsage.isAsking) return;
    const bool isAlive = m_agyUsage.process.IsRunning();
    for (const std::string& line : m_agyUsage.process.ReadLines()) m_agyUsage.buffer += line + "\n";
    if (!isAlive && !m_agyUsage.process.IsRunning()) {
        const std::string id = m_agyUsage.accountId;
        m_agyUsage.isAsking = false;
        const auto parsed = AgyLink::ParseUsage(m_agyUsage.buffer);
        if (!parsed.empty()) {
            const int64_t now = Now();
            assistant.shared.agyLimitsByAccount[id] = parsed;
            assistant.shared.agyUsageReadByAccount[id] = now;
            if (id.empty()) assistant.shared.agyLimits = parsed, assistant.shared.agyUsageRead = now;
        }
        StartNextAgyUsage(assistant);
    }
}

void AccountsPage::DrawGrid(App& app, const std::vector<Card>& cards) {
    const float gap = Px(metric::kWideMargin), room = ImGui::GetContentRegionAvail().x;
    const size_t inRow = static_cast<size_t>(std::clamp(static_cast<int>((room + gap) / (Px(kLeastCard) + gap)), 1, kMostInRow));
    const float width = ImFloor((room - gap * static_cast<float>(inRow - 1)) / static_cast<float>(inRow));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    for (size_t first = 0; first < cards.size(); first += inRow) {
        const size_t end = std::min(first + inRow, cards.size());
        float height = 0; // all of a row are as high as the one that needs the most
        for (size_t i = first; i < end; ++i) height = std::max(height, m_heights.contains(cards[i].key) ? m_heights[cards[i].key] : Px(kFirstHeight));
        for (size_t i = first; i < end; ++i) {
            if (i > first) ImGui::SameLine();
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kWideMargin)));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, Px(metric::kLargeCorner));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, color::kSurface);
            ImGui::PushStyleColor(ImGuiCol_Border, cards[i].isUsed ? color::kBlue : color::kLine);
            ImGui::BeginChild(cards[i].key.c_str(), {width, height}, ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar(3);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(6), Px(6)));
            cards[i].draw();
            ImGui::PopStyleVar();
            ImGui::EndChild();
            float& kept = m_heights[cards[i].key];
            if (std::exchange(kept, m_needed) != m_needed) app.host.Wake(); // the next frame has the height
        }
    }
    ImGui::PopStyleVar();
}

/// Goes to the bottom of the card, where buttons of this width end at its right side, and notes what the card needs.
void AccountsPage::StartFoot(float width) {
    const float margin = Px(metric::kWideMargin), field = ImGui::GetTextLineHeight() + 2 * ImFloor((Px(metric::kField) - ImGui::GetTextLineHeight()) / 2), top = ImGui::GetCursorPosY() + Px(metric::kGap);
    m_needed = ImCeil(top + field + margin);
    ImGui::SetCursorPos({std::max(margin, ImGui::GetWindowWidth() - margin - width), std::max(top, ImGui::GetWindowHeight() - margin - field)});
}

void AccountsPage::DrawName(Assistant& assistant, Account& account) {
    const FieldRow field;
    if (std::exchange(m_wantsName, false)) ImGui::SetKeyboardFocusHere();
    const bool ends = ImGui::InputText("##name", &m_name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) return void(m_isRenaming = false);
    if (!ends && !ImGui::IsItemDeactivated()) return;
    if (!m_name.empty()) account.name = m_name, assistant.shared.hasChanged = true;
    m_isRenaming = false;
}

/// Returns if the account can be gone.
bool AccountsPage::DrawButtons(App& app, Assistant& assistant, Account& account) {
    Accounts& accounts = assistant.shared.accounts;
    const bool isUsed = &account == &accounts.InUse();
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    if (m_isLeaving && m_leaving == account.Id()) {
        Wrapped("Log out of " + account.name + "? Its conversations stay on this computer.", color::kGold);
        StartFoot(CardButtonWidth("Log out") + gap + CardButtonWidth("Cancel"));
        if (CardButton("Log out")) accounts.Login(account, false), m_isLeaving = false;
        ImGui::SameLine();
        if (CardButton("Cancel")) m_isLeaving = false;
        return false;
    }
    if (account.isLoggingIn) {
        StartFoot(ButtonWidth(icon::kRefreshCw, "Open again") + gap + ButtonWidth(icon::kX, "Cancel"));
        return DrawWaitingLogin(assistant, account);
    }
    const bool isAsked = account.state == Account::State::Unknown && account.isAskingStatus;
    const bool canLogIn = account.state != Account::State::In && !isAsked, canUse = !isUsed && account.state != Account::State::Out;
    StartFoot((canUse ? CardButtonWidth("Use") : 0) + (canUse && canLogIn ? gap : 0) + (canLogIn ? CardButtonWidth("Log in") : 0));
    if (canUse && CardButton("Use")) assistant.UseAccount(app, account, false);
    if (canUse) Tooltip("All the conversations with Claude go on with this one");
    if (canUse && canLogIn) ImGui::SameLine();
    if (canLogIn) {
        if (CardButton("Log in", account.state == Account::State::Out)) accounts.Login(account, true);
        Tooltip("Opens the login of Claude Code itself, in a window of its own. The editor never sees the password or the key");
    }
    if (!canUse && !canLogIn) ImGui::Dummy({0, 0});
    return false;
}

void AccountsPage::DrawMenu(App& app, Assistant& assistant, Account& account, size_t index) {
    Accounts& accounts = assistant.shared.accounts;
    GoToMenu();
    if (IconButton("more", icon::kEllipsis, ("More about " + account.name).c_str())) ImGui::OpenPopup("##more");
    if (!BeginMenuPopup("##more")) return;
    if (MenuEntry("Rename", icon::kPencil)) m_isRenaming = m_wantsName = true, m_renamed = account.Id(), m_name = account.name;
    if (MenuEntry("Look again", icon::kRefreshCw)) account.isLoginLost = false, accounts.AskStatus(account), accounts.AskUsage(account); // a login made outside the editor counts
    if (account.service.empty() && MenuEntry(account.isOn ? "Do not go on with it when a limit ends" : "Go on with it when a limit ends", account.isOn ? icon::kEyeOff : icon::kEye)) account.isOn = !account.isOn, assistant.shared.hasChanged = true;
    // The next one in its own part of the page: an account of Claude and one of a service can be beside each other in the list.
    const size_t count = accounts.All().size();
    const auto isBeside = [&](size_t other) { return accounts.All()[other]->service.empty() == account.service.empty(); };
    size_t above = index, below = index + 1;
    while (above > 0 && !isBeside(above - 1)) --above;
    while (below < count && !isBeside(below)) ++below;
    if (MenuEntry("Move up", icon::kArrowUp, nullptr, false, above > 0)) accounts.Move(index, above - 1), assistant.shared.hasChanged = true;
    if (MenuEntry("Move down", icon::kArrowDown, nullptr, false, below < count)) accounts.Move(index, below), assistant.shared.hasChanged = true;
    ImGui::Separator();
    if (account.state == Account::State::In && account.service.empty() && MenuEntry("Log out...", icon::kLogOut)) m_isLeaving = true, m_leaving = account.Id();
    if (account.state != Account::State::In && !account.isLoggingIn && MenuEntry("Log in again...", icon::kLogIn)) accounts.Login(account, true);
    if (MenuEntry("Open its folder", icon::kFolderOpen)) app.host.OpenFolder(accounts.FolderOf(account));
    const bool canForget = accounts.All().size() > 1 && &account != &accounts.InUse();
    if (MenuEntry("Take it out of this list", icon::kX, nullptr, false, canForget)) accounts.Forget(account), assistant.shared.hasChanged = true;
    Tooltip(kFolderStays);
    ImGui::EndPopup();
}

void AccountsPage::DrawOne(App& app, Assistant& assistant, size_t index) {
    using State = Account::State;
    if (index >= assistant.shared.accounts.All().size()) return; // a card before this one took its account out of the list
    Account& account = *assistant.shared.accounts.All()[index];
    const bool isUsed = &account == &assistant.shared.accounts.InUse();
    Head head{.logo = account.service.empty() ? LogoOf("claude").sign : icon::kGlobe, .tint = account.service.empty() ? LogoOf("claude").tint : color::kText, .name = account.name, .isUsed = isUsed, .isOut = account.state == State::Out, .below = "", .about = ""};
    head.nameTint = !account.isOn && !isUsed ? color::kFaint : head.isOut ? color::kMuted : color::kText;
    std::string plan = account.plan;
    if (!plan.empty()) plan[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(plan[0])));
    head.below = !account.service.empty() ? AccountStateText(account) : plan.empty() ? "Claude" : plan.starts_with("Claude") ? plan : "Claude " + plan;
    AddLine(head.about, account.state == State::Failed ? "" : account.detail);
    if (!account.isOn) AddLine(head.about, "The conversations do not go on with it when a limit ends");
    if (account.limitsRead) AddLine(head.about, ReadText(account.limitsRead));
    if (m_isRenaming && m_renamed == account.Id()) DrawHead(head, [&] { DrawName(assistant, account); });
    else DrawHead(head);
    if (account.isLoggingIn || account.isLoggingOut) app.host.Wake();
    if (!account.service.empty()) Wrapped(account.service == kRouterAccount ? "It goes by your plans in the router. The model is chosen in the account of a conversation" : "Paid from the credit there. The model is chosen in the account of a conversation", color::kFaint);
    else if (account.isLoggingIn || account.isLoggingOut) Wrapped(AccountStateText(account), color::kBlue);
    else if (account.state == State::Out) Wrapped("Log in to see how much is left", color::kFaint);
    else if (account.state != State::In) Wrapped(AccountStateText(account), account.state == State::Failed ? color::kGold : color::kFaint);
    else if (!account.limits.empty()) DrawLimits(account.limits, account.ceiling);
    else Wrapped(account.isAskingUsage ? "Asking for the limits..." : "Claude Code did not tell the limits of this account", color::kFaint);
    if (account.service.empty() && account.state == State::In && !account.isLoggingIn && !account.isLoggingOut) DrawCeiling(app, AccountCeilings::KeyOf(account), account.name, account.limits, account.usageRead);
    if (!DrawButtons(app, assistant, account)) DrawMenu(app, assistant, account, index); // the last, since it can take the account out of the list
}

void AccountsPage::DrawOffers(App&, Assistant& assistant) {
    Accounts& accounts = assistant.shared.accounts;
    const std::vector<std::filesystem::path> offers = accounts.Offers();
    if (offers.empty()) return;
    SectionTitle("Found on this computer", "");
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

/// What the button "Add account" opens: of which AI, and a name for it.
void AccountsPage::DrawNew(Assistant& assistant) {
    if (!BeginMenuPopup("##add")) return;
    AgentShared& shared = assistant.shared;
    const auto canAdd = [](const ProviderSpec& spec) { return spec.id == "claude" || !spec.program.empty(); };
    if (std::ranges::none_of(shared.providers, [&](const ProviderSpec& spec) { return spec.id == m_newOf && canAdd(spec); })) m_newOf = "claude";
    if (ImGui::IsWindowAppearing()) m_problem.clear();
    ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
    for (const ProviderSpec& spec : shared.providers)
        if (canAdd(spec) && MenuEntry(spec.name.c_str(), LogoOf(spec.id).sign, nullptr, m_newOf == spec.id)) m_newOf = spec.id;
    ImGui::PopItemFlag();
    ImGui::Separator();
    const FieldRow field;
    ImGui::SetNextItemWidth(Px(kLeastCard));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool enters = ImGui::InputTextWithHint("##new", "A name for it, such as work", &m_new, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(m_new.empty());
    if ((TextButton(icon::kLogIn, "Add and log in", true, Px(kLeastCard)) || enters) && !m_new.empty()) {
        if (m_newOf == "claude") {
            m_problem = shared.accounts.AddNew(m_new);
            if (m_problem.empty()) shared.accounts.Login(*shared.accounts.All().back(), true);
        } else {
            m_problem = shared.providerAccounts.AddNew(m_newOf, m_new);
            if (m_problem.empty()) shared.logins[m_newOf + "/" + shared.providerAccounts.Active(m_newOf).id].Open(*shared.FindProvider(m_newOf), shared.providerAccounts.ActiveFolder(m_newOf));
        }
        if (m_problem.empty()) m_new.clear(), shared.hasChanged = true, ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (!m_problem.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + Px(kLeastCard));
        Tinted(m_problem.c_str(), color::kRed);
        ImGui::PopTextWrapPos();
    }
    ImGui::EndPopup();
}

bool AccountsPage::DrawMissing(App& app, Assistant& assistant, const ProviderSpec& spec) {
    const bool isKimi = spec.id == "kimi";
    const std::string name = isKimi ? "Kimi Code" : spec.name;
    const std::string package = isKimi ? "@moonshot-ai/kimi-code" : "@xai-official/grok";
    const std::filesystem::path& npm = assistant.shared.npmProgram;
    Installation& install = m_installs[spec.id];
    bool looksAgain = false;
    if (install.isRunning && !install.process.IsRunning()) {
        install.isRunning = false, looksAgain = true;
        install.problem = install.process.ExitCode() ? "npm could not install it. To see why, run this in a terminal: npm install -g " + package : name + " was not found after the installation";
    }
    DrawHead({.logo = LogoOf(spec.id).sign, .name = spec.name, .nameTint = color::kMuted, .below = name + " is not installed", .about = ""});
    if (install.isRunning) app.host.Wake(), Wrapped("The installation works in the window that opened", color::kBlue);
    else if (npm.empty()) Wrapped("To install it, this computer needs Node.js, from nodejs.org", color::kGold);
    else if (!looksAgain && !install.problem.empty()) Wrapped(install.problem, color::kGold);
    else Wrapped("With it you log in with your plan of " + spec.name + ", without a key.", color::kFaint);
    if (install.isRunning) return StartFoot(0), ImGui::Dummy({0, 0}), looksAgain;
    StartFoot(CardButtonWidth("Look again") + ImGui::GetStyle().ItemSpacing.x + CardButtonWidth("Install"));
    looksAgain |= CardButton("Look again");
    ImGui::SameLine();
    ImGui::BeginDisabled(npm.empty());
    if (CardButton("Install", true)) {
        std::filesystem::path program = npm;
        std::vector<std::string> arguments = {"install", "-g", package};
        const bool isCheck = npm.extension() == ".py"; // which has nobody to read a window
        const std::wstring variables = VariablesOfAgent(npm, "", {});
        install.isRunning = PrepareProgramLaunch(program, arguments) && (isCheck ? install.process.Start(program, arguments, HomeOfUser(), variables) : install.process.StartInTerminal(program, arguments, variables, HomeOfUser()));
        install.problem = install.isRunning ? "" : "npm could not be started";
    }
    ImGui::EndDisabled();
    Tooltip(("Runs npm install -g " + package + " in a window of its own").c_str());
    return looksAgain;
}

/// The quota of Antigravity, isolated per account via the OS keyring (libsecret on Linux, Credential Manager on Windows).
bool AccountsPage::DrawAntigravity(Assistant& assistant, const ProviderAccount& account) {
    std::vector<AccountLimit> limits;
    const auto found = assistant.shared.agyLimitsByAccount.find(account.id);
    const std::vector<AgyUsageLimit>& source = found != assistant.shared.agyLimitsByAccount.end() ? found->second
                                               : account.id.empty()                             ? assistant.shared.agyLimits
                                                                                                : std::vector<AgyUsageLimit>{};
    for (const AgyUsageLimit& limit : source)
        if (!limit.disabled) limits.push_back({limit.group + " - " + limit.window, limit.used, limit.returns});
    const bool isAsking = (m_agyUsage.isAsking && m_agyUsage.accountId == account.id)
                          || std::ranges::find(m_agyUsageQueue, account.id) != m_agyUsageQueue.end();
    if (!limits.empty()) DrawLimits(limits);
    else if (isAsking) Wrapped("Reading quota usage...", color::kFaint);
    else if (!account.id.empty() && !AgyLink::HasSavedSecretFor(account.id)) Wrapped("Log in to save this account's credentials and read its quota.", color::kFaint);
    else Wrapped("No quota information yet.", color::kFaint);
    return !limits.empty();
}

void AccountsPage::DrawProvider(App& app, Assistant& assistant, const ProviderSpec& spec, const ProviderAccount& account, bool isOpening, Json& logins) {
    using State = ProviderLogin::State;
    ProviderAccounts& store = assistant.shared.providerAccounts;
    const std::string key = spec.id + "/" + account.id;
    const bool isUsed = account.id == store.Active(spec.id).id, isTold = !spec.statusArgs.empty(), isAgy = spec.id == "antigravity", hasPlan = PlanUsage::IsTold(spec.id);
    ProviderLogin& login = assistant.shared.logins[key];
    login.Update(spec, account.folder, isOpening);
    if (login.IsAsking() || login.IsWaiting()) app.host.Wake();
    if (isTold) logins[key] = login.Text(spec);
    const bool isIn = isTold && login.Now() == State::In;
    PlanUsage* usage = hasPlan ? &assistant.planUse[key] : nullptr;
    if (usage) {
        if (isOpening) usage->Want();
        usage->Update(spec, account.folder, login);
        if (usage->IsAsking()) app.host.Wake();
    }

    Head head{.logo = LogoOf(spec.id).sign, .name = account.id.empty() ? spec.name : account.name, .isUsed = isUsed, .isOut = isTold && login.Now() == State::Out, .below = "", .about = ""};
    if (head.isOut) head.nameTint = color::kMuted;
    head.below = usage && isIn && !usage->Plan().empty() ? usage->Plan() : isIn && IsOfPlan(spec.id) ? "Your plan" : isIn ? login.Text(spec) : account.folder.empty() ? "Default account" : "Account of its own";
    if (!account.id.empty()) head.below = spec.name + " \u00b7 " + head.below;
    if (isTold) AddLine(head.about, login.Text(spec));
    AddLine(head.about, account.folder.empty() ? "Default CLI folder" : PathText(account.folder));
    if (const int64_t read = usage ? usage->ReadAt() : isAgy && account.folder.empty() ? assistant.shared.agyUsageRead : 0) AddLine(head.about, ReadText(read));
    DrawHead(head);

    bool hasQuota = false;
    if (login.IsWaiting()) Wrapped(login.Text(spec), color::kBlue);
    else if (isAgy) hasQuota = DrawAntigravity(assistant, account);
    else if (!isTold) Wrapped(spec.name + " does not tell if it is logged in", color::kFaint);
    else if (login.Now() == State::Out) Wrapped(login.Text(spec) == "Not logged in" ? "Log in to use it here" : login.Text(spec), color::kFaint);
    else if (!isIn) Wrapped(login.Text(spec), login.Now() == State::Failed ? color::kGold : color::kFaint);
    else if (usage) {
        const AccountCeilings::Entry* kept = assistant.shared.ceilings.Find(key); // another window, or this one before it started, may know more
        const bool isKept = kept && kept->read > usage->ReadAt();
        const std::vector<AccountLimit> limits = isKept ? kept->limits : usage->Limits();
        DrawPlanUse(*usage, limits, kept ? kept->most : kNoCeiling);
        DrawCeiling(app, key, head.name, limits, isKept ? kept->read : usage->ReadAt());
    }
    else Wrapped("The editor does not read the limits of " + spec.name, color::kFaint);

    const auto logIn = [&](bool isLogin) {
        if (isAgy) {
            const std::string activeId = store.Active("antigravity").id;
            if (!AgyLink::HasSavedSecretFor(activeId)) AgyLink::SaveActiveSecretFor(activeId);
            if (OpenProviderLogin(m_providerLogin, spec, account.folder, isLogin)) {
                m_providerLoginAccountId = account.id;
                m_providerLoginIsLogin = isLogin;
                m_providerLoginRunning = true;
            }
        } else {
            login.Open(spec, account.folder);
        }
    };
    const bool opensAgain = isTold && login.IsWaiting(), canLogIn = !opensAgain && !hasQuota && !isIn && !(isTold && login.Now() == State::Unknown);
    const char* const logInText = opensAgain ? "Open again" : "Log in";
    const bool hasLogin = opensAgain || canLogIn;
    StartFoot((isUsed ? 0 : CardButtonWidth("Use")) + (!isUsed && hasLogin ? ImGui::GetStyle().ItemSpacing.x : 0) + (hasLogin ? CardButtonWidth(logInText) : 0));
    if (!isUsed && CardButton("Use")) {
        if (isAgy) AgyLink::ActivateSecretFor(account.id);
        store.Use(spec.id, account.id), assistant.shared.hasChanged = true;
    }
    if (!isUsed && hasLogin) ImGui::SameLine();
    if (hasLogin && CardButton(logInText, head.isOut && !opensAgain)) logIn(true);
    if (opensAgain) Tooltip("Ends the login that waits and opens it once more");
    if (isUsed && !hasLogin) ImGui::Dummy({0, 0});

    GoToMenu();
    if (IconButton("more", icon::kEllipsis, ("More about " + (account.id.empty() ? spec.name : account.name + " of " + spec.name)).c_str())) ImGui::OpenPopup("##more");
    if (!BeginMenuPopup("##more")) return;
    const bool canRefreshAgy = isAgy && !assistant.shared.agyProgram.empty() && ((account.folder.empty() && assistant.shared.WhyNoAgyCommands().empty()) || AgyLink::HasSavedSecretFor(account.id));
    if (canRefreshAgy && MenuEntry("Refresh", icon::kRefreshCw)) AskAntigravity(assistant, account.id, true);
    if (MenuEntry(isAgy ? "Log in" : "Log in again or with another account...", icon::kLogIn)) logIn(true);
    if (isAgy && MenuEntry("Log out", icon::kLogOut)) logIn(false);
    if (!account.id.empty()) {
        ImGui::Separator();
        if (MenuEntry("Take it out of this list", icon::kX)) {
            if (isAgy) AgyLink::ForgetSecretFor(account.id);
            store.Forget(spec.id, account.id);
            assistant.shared.logins.erase(key), assistant.planUse.erase(key);
            assistant.shared.hasChanged = true;
        }
        Tooltip(kFolderStays);
    }
    ImGui::EndPopup();
}

void AccountsPage::DrawOtherProviders(App& app, Assistant& assistant) {
    // Also when it comes back after another tab was in its place, where the person can have logged in.
    const bool isOpening = ImGui::GetFrameCount() > std::exchange(m_seen, ImGui::GetFrameCount()) + 1;
    UpdateAntigravity(assistant);
    if (m_agyUsage.isAsking || m_providerLoginRunning) app.host.Wake();
    Json logins = Json::object();
    bool looksAgain = false;
    std::vector<Card> cards;
    for (const ProviderSpec& spec : assistant.shared.providers) {
        if (spec.program.empty() && (spec.id == "kimi" || spec.id == "grok") && IsReadyProvider(spec.name)) cards.push_back({spec.id, false, [&] { looksAgain |= DrawMissing(app, assistant, spec); }});
        if (spec.id == "claude" || spec.program.empty()) continue;
        const std::string active = assistant.shared.providerAccounts.Active(spec.id).id;
        for (const ProviderAccount& account : assistant.shared.providerAccounts.List(spec.id)) cards.push_back({spec.id + "/" + account.id, account.id == active, [&, account] { DrawProvider(app, assistant, spec, account, isOpening, logins); }});
    }
    if (!cards.empty()) SectionTitle("Other AIs", "each one works beside Claude"), DrawGrid(app, cards);
    m_loginState = logins.dump();
    if (looksAgain) assistant.FindProgram(); // it makes the list of above anew
}

/// The two buttons at the right of the title of the page.
void AccountsPage::DrawTop(Assistant& assistant) {
    const ImVec2 below = ImGui::GetCursorPos();
    const float gap = Px(6), room = ImGui::GetWindowWidth() - Px(metric::kWideMargin);
    const bool isNarrow = ImGui::GetWindowWidth() < Px(kNarrow);
    const float width = isNarrow ? 2 * Px(metric::kAction) : ButtonWidth(icon::kRefreshCw, "Read again") + ButtonWidth(icon::kPlus, "Add account");
    ImGui::SetCursorPos({room - width - gap, ImGui::GetCursorStartPos().y + Px((metric::kPanelTitle - (isNarrow ? metric::kAction : metric::kField)) / 2)});
    const bool reads = isNarrow ? IconButton("again", icon::kRefreshCw, "Read again") : TextButton(icon::kRefreshCw, "Read again");
    if (!isNarrow) Tooltip("Asks the programs once more who is logged in and how much is used. It costs no tokens");
    ImGui::SameLine(0, gap);
    if (isNarrow ? IconButton("add", icon::kPlus, "Add account") : TextButton(icon::kPlus, "Add account", true)) ImGui::OpenPopup("##add");
    if (reads) ReadAgain(assistant);
    DrawNew(assistant);
    ImGui::SetCursorPos(below);
}

/// The switch of DrawAutomatic as one row of the page.
void AccountsPage::DrawSwitch(Assistant& assistant) {
    constexpr const char* kLabel = "Go on with another account when one reaches its limit";
    bool& isOn = assistant.shared.accounts.isAutomatic;
    const float margin = Px(metric::kWideMargin), width = ImGui::GetContentRegionAvail().x, track = Px(34), thick = Px(18), info = Px(metric::kIcon + 6);
    const float wrap = width - 3 * margin - track - info;
    const ImVec2 from = ImGui::GetCursorScreenPos(), text = ImGui::CalcTextSize(kLabel, nullptr, false, wrap);
    const float height = text.y + 2 * Px(11), middle = from.y + height / 2, right = from.x + width - margin;
    if (ImGui::InvisibleButton("##automatic", {width, height}, ImGuiButtonFlags_EnableNav)) isOn = !isOn, assistant.shared.hasChanged = true;
    const bool isHovered = ImGui::IsItemHovered();
    NameItem(kLabel);
    Tooltip((std::string(kAboutAutomatic) + " It also goes on when the login of the one in use is lost.").c_str());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + width, from.y + height}, isHovered ? color::kHover : color::kSurface, Px(metric::kLargeCorner));
    draw->AddRect(from, {from.x + width, from.y + height}, color::kLine, Px(metric::kLargeCorner));
    draw->AddText(nullptr, 0, {from.x + margin, middle - text.y / 2}, color::kText, kLabel, nullptr, wrap);
    draw->AddText({from.x + margin + text.x + Px(6), middle - ImGui::GetTextLineHeight() / 2}, color::kFaint, icon::kInfo);
    draw->AddRectFilled({right - track, middle - thick / 2}, {right, middle + thick / 2}, isOn ? color::kBlue : color::kSelection, thick / 2);
    draw->AddCircleFilled({isOn ? right - thick / 2 : right - track + thick / 2, middle}, thick / 2 - Px(2), isOn ? color::kBackground : color::kMuted);
}

/// When the limits were read, and what Anthropic says.
void AccountsPage::DrawEnd(Assistant& assistant) {
    int64_t read = 0; // of the oldest that is shown
    const auto take = [&](int64_t time) { read = time && (!read || time < read) ? time : read; };
    for (const auto& account : assistant.shared.accounts.All())
        if (account->state == Account::State::In) take(account->limitsRead);
    for (const auto& [key, usage] : assistant.planUse) take(usage.ReadAt());
    if (!assistant.shared.agyProgram.empty()) take(assistant.shared.agyUsageRead);
    ImGui::Dummy({0, Px(metric::kGap)});
    Wrapped((read ? ReadText(read) + ". " : "") + "Use only accounts that are yours.", color::kFaint);
    Tooltip("Anthropic does not allow an account to be shared with another person, and the limits of a member of a team are of that member.");
    PushText(nullptr, metric::kSmallText);
    ImGui::PushStyleColor(ImGuiCol_TextLink, color::kMuted);
    for (const auto& [text, link] : {std::pair{"What Anthropic says about limits", kLimits}, std::pair{"Terms of Anthropic", kTerms}, std::pair{"Several accounts in Claude Code", kManyAccounts}}) {
        ImGui::SameLine(0, Px(metric::kWideMargin));
        if (ImGui::GetContentRegionAvail().x < ImGui::CalcTextSize(text).x) ImGui::NewLine();
        ImGui::TextLinkOpenURL(text, link);
    }
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void AccountsPage::Draw(App& app, Assistant& assistant) {
    DrawTop(assistant);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##accounts", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(6), Px(6)));
    DrawSwitch(assistant);
    const Accounts& accounts = assistant.shared.accounts;
    std::vector<Card> cards, others;
    for (size_t i = 0; i < accounts.All().size(); ++i) {
        const Account& account = *accounts.All()[i];
        (account.service.empty() ? cards : others).push_back({"claude/" + account.Id(), &account == &accounts.InUse(), [&, i] { DrawOne(app, assistant, i); }});
    }
    SectionTitle("Claude", cards.size() == 1 ? "1 account" : std::format("{} accounts{}", cards.size(), accounts.InUse().service.empty() ? ", one in use" : ""), "All the conversations with Claude use one account. When you choose another, they go on with it and keep what was said.");
    DrawGrid(app, cards);
    DrawOffers(app, assistant);
    if (!others.empty()) SectionTitle("Other models", "they answer in Claude Code in the place of Claude", "No conversation goes on with one of these by itself. You choose it here, or in the menu of the model below the message box."), DrawGrid(app, others);
    DrawOtherProviders(app, assistant);
    DrawEnd(assistant);
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

} // namespace next
