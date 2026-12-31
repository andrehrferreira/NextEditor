#include "agent/composer.h"
#include "agent/assistant.h"
#include "agent/draw_entries.h"
#include "agent/model_menu.h"
#include "agent/spending.h"
#include "agent/text_page.h"
#include "app/app.h"
#include "platform/clipboard.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include <new>

namespace next {
namespace {

// Measures of the extension: a list of at most 300, a footer of 26 with 5 around it, a send button with a corner of 5.
constexpr float kListHeight = 300;
constexpr float kLongestField = 200;
/// Width of the menu of the model, with the field for another name and the bar that scrolls it.
constexpr float kModelMenu = 270;
constexpr float kFooterPadding = 5;
constexpr size_t kMostMentions = 50;
/// Seconds for a picture of the clipboard to arrive.
constexpr double kPastePatience = 10;
constexpr ImU32 kBox = IM_COL32(37, 38, 39, 255);
constexpr ImU32 kSend = brand::kBlue;
constexpr ImU32 kSendHover = brand::kViolet;

struct Native {
    ChatCommand command;
    const char* group;
    const char* icon;
    const char* title;
    /// The word after "/", as in Claude Code.
    const char* word;
    const char* detail;
};
constexpr Native kNatives[] = {
    {ChatCommand::AttachFile, "Context", icon::kImage, "Attach files", "attach", "Files and pictures of this computer"},
    {ChatCommand::AttachFolder, "Context", icon::kFolder, "Attach a folder", "folder", "Claude reads what it needs from it"},
    {ChatCommand::Mention, "Context", icon::kFileText, "Mention something of the project", "mention", "The same as writing @"},
    {ChatCommand::Clear, "Context", icon::kPlus, "New conversation", "clear", "The one of now stays in the list"},
    {ChatCommand::History, "Context", icon::kHistory, "Go on with another conversation", "resume", "The list of the ones of before"},
    {ChatCommand::Rewind, "Context", icon::kUndo2, "Rewind", "rewind", "Back to the last message, with the files or without them"},
    {ChatCommand::Fork, "Context", icon::kGitBranch, "Fork", "fork", "Another conversation that knows all of this one"},
    {ChatCommand::Rename, "Context", icon::kPencil, "Rename the conversation", "rename", ""},
    {ChatCommand::Copy, "Context", icon::kCopy, "Copy the last answer", "copy", "As Markdown"},
    {ChatCommand::Export, "Context", icon::kDownload, "Export the conversation", "export", "All of it to the clipboard, as Markdown"},
    {ChatCommand::Aside, "Context", icon::kMessageSquare, "Ask beside the conversation", "btw", "The answer does not become part of it"},
    {ChatCommand::Context, "Context", icon::kGauge, "How full the memory is", "context", ""},
    {ChatCommand::Model, "Model", icon::kBot, "Switch the model", "model", "And how much it thinks"},
    {ChatCommand::Mode, "Model", icon::kShieldCheck, "What it can do by itself", "permissions", "Ask, edit automatically or only plan"},
    {ChatCommand::Accounts, "Model", icon::kUser, "Accounts and limits", "login", "Log in, log out, choose the one in use"},
    {ChatCommand::Servers, "Customize", icon::kPlug, "MCP servers", "mcp", "What is connected, on and off"},
    {ChatCommand::FocusView, "Customize", icon::kEye, "Focus view", "focus", "Only what you wrote and the answers"},
    {ChatCommand::Settings, "Customize", icon::kSettings, "Settings", "config", ""},
};
/// Other words of Claude Code for the same.
constexpr std::pair<std::string_view, ChatCommand> kAliases[] = {{"new", ChatCommand::Clear}, {"reset", ChatCommand::Clear}, {"continue", ChatCommand::History}, {"logout", ChatCommand::Accounts}, {"usage", ChatCommand::Accounts},
                                                                 {"checkpoint", ChatCommand::Rewind}, {"branch", ChatCommand::Fork}, {"effort", ChatCommand::Effort}, {"settings", ChatCommand::Settings}, {"plan", ChatCommand::Mode}};

std::string Lower(std::string_view text) {
    std::string lower(text);
    for (char& letter : lower) letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
    return lower;
}

ChatCommand NativeOf(std::string_view word) {
    const auto native = std::ranges::find(kNatives, word, [](const Native& each) { return std::string_view(each.word); });
    if (native != std::end(kNatives)) return native->command;
    const auto alias = std::ranges::find(kAliases, word, &std::pair<std::string_view, ChatCommand>::first);
    return alias == std::end(kAliases) ? ChatCommand::None : alias->second;
}

std::string NameOfModel(const Assistant& assistant, const std::string& value) {
    const Conversation& tab = assistant.Active();
    const auto& list = assistant.shared.ModelsOf(tab.ProviderId());
    const auto found = std::ranges::find(list, value, &ModelChoice::value);
    if (found != list.end()) return found->name;
    if (value.empty()) return tab.ProviderId() == "claude" ? "Default model" : tab.ProviderName();
    std::string name = value;
    name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

/// Before a provider tells its list, the names that it always takes.
std::vector<ModelChoice> ModelsOf(const Assistant& assistant, const std::string& providerId) {
    const Conversation& tab = assistant.Active();
    if (providerId != "claude") {
        const auto& cached = assistant.shared.ModelsOf(providerId);
        if (!cached.empty()) return cached;
        return {{"", "Default model", "Loading models from " + tab.ProviderName() + "...", {}, false}};
    }
    if (!assistant.shared.models.empty()) return assistant.shared.models;
    const std::vector<std::string> efforts = {"low", "medium", "high"};
    return {{"", "Default model", "The one that you chose in Claude Code", efforts, false}, {"opus", "Opus", "", efforts, false}, {"sonnet", "Sonnet", "", efforts, false}, {"haiku", "Haiku", "", {}, false}};
}

const AgentMode& ModeOf(const std::string& id) {
    const auto found = std::ranges::find(AgentModes(), id, [](const AgentMode& mode) { return std::string(mode.id); });
    return found == AgentModes().end() ? AgentModes().front() : *found;
}

/// If Claude Code has this mode here: its Auto is only for some models.
bool HasMode(const Assistant& assistant, const Conversation& tab, std::string_view id) {
    if (id == "bypassPermissions") return GetSettings().On("agent.bypass");
    if (id != "auto" || tab.Mode() == "auto") return true;
    const auto model = std::ranges::find(assistant.shared.models, tab.Model().empty() ? "default" : tab.Model(), &ModelChoice::value);
    return model != assistant.shared.models.end() && model->hasAuto;
}

std::string TitleOfMode(const Assistant& assistant, const std::string& id) {
    const std::string& provider = assistant.Active().ProviderId();
    if (provider == "claude") return ModeOf(id).name;
    const std::vector<ProviderModeInfo> modes = assistant.shared.ModesOf(provider);
    if (const auto found = std::ranges::find(modes, id, &ProviderModeInfo::id); found != modes.end()) return found->name;
    if (id.empty() || id == "default") return "Default";
    return ModeOf(id).id == id ? ModeOf(id).name : id; // never the name of another one
}

/// A button of the footer: no plate until the mouse is over it, and 26 high.
bool FooterButton(const char* id, const std::string& text, const char* tooltip, ImU32 tint = color::kMuted) {
    ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    PushText(nullptr, metric::kSmallText);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(Px(5), ImFloor((Px(metric::kField) - ImGui::GetFontSize()) / 2)));
    const bool pressed = ImGui::Button((text + "###" + id).c_str());
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::PopStyleColor(2);
    Tooltip(tooltip);
    return pressed;
}

/// The menu that comes next goes over the button that opened it. One of this `width` stays in the window.
void PutMenuOverLast(bool isRight, float width = 0) {
    const ImGuiViewport& window = *ImGui::GetWindowViewport();
    ImVec2 from = ImGui::GetItemRectMin(), to = ImGui::GetItemRectMax();
    from.x = std::min(from.x, window.WorkPos.x + window.WorkSize.x - width);
    const float bottom = from.y - Px(metric::kGap);
    ImGui::SetNextWindowPos({isRight ? to.x : from.x, bottom}, ImGuiCond_Always, {isRight ? 1.0f : 0.0f, 1});
    ImGui::SetNextWindowSizeConstraints({0, 0}, {FLT_MAX, bottom - window.WorkPos.y}); // it scrolls when there is no more room above
}

float FooterWidth(const std::string& text) {
    PushText(nullptr, metric::kSmallText);
    const float width = ImGui::CalcTextSize(text.c_str()).x + 2 * Px(5);
    ImGui::PopFont();
    return width;
}

/// What the next step costs for reading the conversation, as text after its size. Empty for models with other prices.
std::string CostOfStep(const Conversation& tab) {
    return tab.HasOtherModel() || tab.Provider() != AgentProvider::Claude ? "" : ", next step " + ShortCount(static_cast<int64_t>(static_cast<double>(tab.Size()) * price::kRead));
}

std::string SizeTip(const Conversation& tab) {
    std::string tip = "This conversation has " + ShortCount(tab.Size()) + " tokens, and each step reads all of them.";
    if (!CostOfStep(tab).empty())
        tip += std::format("\nWhile the model remembers it, that costs as much as {} new tokens. After a long pause it costs as much as {}.", ShortCount(static_cast<int64_t>(static_cast<double>(tab.Size()) * price::kRead)),
                           ShortCount(static_cast<int64_t>(static_cast<double>(tab.Size()) * price::kWrittenHour)));
    return tip + "\nClick for more";
}

bool ShowsRing(const Conversation& tab) { return tab.Context().Share() * 100 >= static_cast<double>(GetSettings().Number("agent.context-warning")); }

/// Part of the memory of the model that is used, as a ring that fills.
void Ring(ImVec2 center, float share) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float radius = Px(6), start = -IM_PI / 2;
    draw->AddCircle(center, radius, color::kLine, 0, Px(2));
    draw->PathArcTo(center, radius, start, start + 2 * IM_PI * std::clamp(share, 0.02f, 1.0f));
    draw->PathStroke(share > 0.85f ? color::kGold : color::kMuted, 0, Px(2));
}

} // namespace

// ─── The text ───────────────────────────────────────────────────────────────

int Composer::Callback(ImGuiInputTextCallbackData* data) {
    auto& composer = *static_cast<Composer*>(data->UserData);
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) return data->EventChar == '\t' && composer.m_dropsTab;
    if (composer.m_edit) {
        const Edit edit = std::move(*composer.m_edit);
        composer.m_edit.reset();
        const int from = std::clamp(edit.from, 0, data->BufTextLen), to = std::clamp(edit.to, from, data->BufTextLen);
        data->DeleteChars(from, to - from);
        data->InsertChars(from, edit.text.c_str());
        data->CursorPos = data->SelectionStart = data->SelectionEnd = from + static_cast<int>(edit.text.size());
    }
    composer.m_cursor = data->CursorPos;
    return 0;
}

void Composer::Change(std::string& text, Edit edit) {
    m_wantsFocus = true;
    if (m_isActive) return void(m_edit = std::move(edit)); // ImGui has its own copy of the text while it is being written
    const size_t from = std::min(static_cast<size_t>(edit.from), text.size()), to = std::clamp(static_cast<size_t>(edit.to), from, text.size());
    text.replace(from, to - from, edit.text);
    m_cursor = static_cast<int>(from + edit.text.size());
}

std::string_view Composer::WordAtCursor(const std::string& text) const {
    const size_t cursor = std::min(static_cast<size_t>(m_cursor), text.size());
    size_t start = cursor;
    while (start > 0 && !std::isspace(static_cast<unsigned char>(text[start - 1]))) --start;
    const std::string_view word = std::string_view(text).substr(start, cursor - start);
    if (word.starts_with('@') || (word.starts_with('/') && start == 0)) return word;
    return {};
}

void Composer::OpenList(Assistant& assistant, const char* start) {
    std::string& text = assistant.Active().draft.text;
    const bool isSlash = *start == '/';
    if (isSlash && !text.empty()) return Change(text, {0, 0, start});
    const int at = std::min(m_cursor, static_cast<int>(text.size()));
    const bool needsSpace = at > 0 && !std::isspace(static_cast<unsigned char>(text[static_cast<size_t>(at) - 1]));
    Change(text, {at, at, (needsSpace ? " " : "") + std::string(start)});
}

void Composer::Attach(App& app, Assistant& assistant, const std::vector<std::filesystem::path>& files) {
    std::vector<Attachment>& attachments = assistant.Active().draft.attachments;
    for (const std::filesystem::path& file : files) {
        std::error_code problem;
        if (file.empty()) continue;
        if (CanSeeFile(file))
            if (std::optional<Attachment> picture = PictureFromFile(file)) {
                attachments.push_back(std::move(*picture));
                continue;
            }
        if (!std::filesystem::exists(file, problem)) {
            app.Notify(LogLevel::Warning, "Agent", PathText(file) + " was not found");
            continue;
        }
        attachments.push_back({Attachment::Kind::File, PathText(file.filename()), PathText(file), "", ""});
    }
    m_wantsFocus = true;
}

void Composer::HandlePaste(App& app, Assistant& assistant) {
    if (!m_isActive || !ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) return;
    if (const std::vector<std::filesystem::path> files = ClipboardFiles(); !files.empty()) return Attach(app, assistant, files);
    if (const char* text = ImGui::GetClipboardText(); text && *text) return;
    if (m_pasted.IsWorking()) return;
    m_pastedIn = assistant.TabName(assistant.Active()), m_pasteGivesUp = ImGui::GetTime() + kPastePatience;
    // The program that it was copied in may make it only now, and a large one takes long to be made smaller.
    m_pasted.Start([]() -> std::optional<Attachment> {
        try {
            return PictureFromBytes(ClipboardPicture(), "Pasted picture");
        } catch (const std::bad_alloc&) {
            return {};
        }
    });
}

void Composer::TakePasted(App& app, Assistant& assistant) {
    if (std::optional<std::optional<Attachment>> read = m_pasted.Take()) {
        Conversation* tab = assistant.Find(m_pastedIn);
        if (tab && *read) tab->draft.attachments.push_back(std::move(**read));
        if (std::exchange(m_sendsPasted, false) && tab == &assistant.Active()) assistant.Send(app);
    } else if (m_pasted.IsWorking() && ImGui::GetTime() >= m_pasteGivesUp) {
        m_pasted.Drop(), m_sendsPasted = false;
        app.Notify(LogLevel::Warning, "Agent", "The picture was not pasted: the program that it was copied in does not answer");
    }
}

Composer::Asked Composer::Send(App& app, Assistant& assistant) {
    Draft& draft = assistant.Active().draft;
    if (draft.text.starts_with('/')) {
        const size_t end = draft.text.find_first_of(" \n");
        const std::string rest = end == std::string::npos ? "" : draft.text.substr(end + 1);
        if (const ChatCommand command = NativeOf(std::string_view(draft.text).substr(1, end == std::string::npos ? end : end - 1)); command != ChatCommand::None) {
            draft.text.clear();
            return {command, rest};
        }
    }
    if (m_pasted.IsWorking() && m_pastedIn == assistant.TabName(assistant.Active())) m_sendsPasted = true;
    else assistant.Send(app);
    return {};
}

// ─── The list over the box ──────────────────────────────────────────────────

std::vector<Composer::Item> Composer::SlashItems(const Assistant& assistant, std::string_view query) const {
    const std::string wanted = Lower(query);
    std::vector<Item> items;
    const auto hasAlias = [&](ChatCommand command) { return !wanted.empty() && std::ranges::any_of(kAliases, [&](const auto& alias) { return alias.second == command && alias.first.starts_with(wanted); }); };
    for (const Native& each : kNatives)
        if (Lower(each.title).contains(wanted) || std::string_view(each.word).contains(wanted) || hasAlias(each.command)) items.push_back({each.icon, each.title, std::string("/") + each.word + (*each.detail ? std::string("  ") + each.detail : ""), each.group, each.command, "", {}});
    std::vector<Item> theirs;
    const Conversation& tab = assistant.Active();
    const auto& cmds = assistant.shared.CommandsOf(tab.ProviderId());
    const std::string group = "Commands of " + tab.ProviderName();
    for (const SlashCommand& each : cmds)
        if (NativeOf(each.name) == ChatCommand::None && Lower(each.name).contains(wanted)) theirs.push_back({icon::kSquareTerminal, "/" + each.name, each.detail.substr(0, each.detail.find('\n')), group, ChatCommand::None, "/" + each.name + " ", {}});
    std::ranges::stable_sort(theirs, std::greater(), [&](const Item& item) { return Lower(item.name).starts_with("/" + wanted); });
    std::ranges::move(theirs, std::back_inserter(items));
    return items;
}

void Composer::FillList(App& app, Assistant& assistant) {
    const std::string word(WordAtCursor(assistant.Active().draft.text));
    if (word != m_query) m_isRefused = false;
    const size_t cmdCount = assistant.shared.CommandsOf(assistant.Active().ProviderId()).size();
    const size_t known = m_files.All().size() + cmdCount;
    if (word.starts_with('@')) m_files.Update(assistant.Active().Folder());
    m_hasList = !word.empty() && !m_isRefused && m_isActive;
    if (word == m_query && known == m_known) return m_hasList = m_hasList && !m_items.empty(), void();
    m_query = word, m_known = known, m_marked = 0, m_scrolls = true;
    m_items.clear();
    if (word.starts_with('/')) {
        m_items = SlashItems(assistant, std::string_view(word).substr(1));
        // The one with exactly this word, also when others that only contain it come before.
        const ChatCommand meant = NativeOf(std::string_view(word).substr(1));
        if (const auto exact = std::ranges::find(m_items, meant, &Item::command); meant != ChatCommand::None && exact != m_items.end()) m_marked = static_cast<size_t>(exact - m_items.begin());
    }
    if (word.starts_with('@'))
        for (Mention& each : FindMentions(app, m_files, std::string_view(word).substr(word.starts_with("@\"") ? 2 : 1), kMostMentions))
            m_items.push_back({each.icon, each.name, each.detail, "", ChatCommand::None, each.text, each.text.empty() ? std::optional(std::move(each.attachment)) : std::nullopt});
    m_hasList = m_hasList && !m_items.empty();
}

Composer::Asked Composer::Choose(Assistant& assistant, const Item& item) {
    Draft& draft = assistant.Active().draft;
    const int end = std::min(m_cursor, static_cast<int>(draft.text.size()));
    if (item.attachment) draft.attachments.push_back(*item.attachment);
    Change(draft.text, {end - static_cast<int>(m_query.size()), end, item.text});
    m_hasList = false;
    return {item.command, ""};
}

Composer::Asked Composer::DrawList(Assistant& assistant, float left, float bottom, float width) {
    Asked asked;
    std::optional<size_t> chosen;
    // These keys belong to the list while it is open, and not to the text.
    for (const ImGuiKey key : {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_Enter, ImGuiKey_KeypadEnter, ImGuiKey_Tab, ImGuiKey_Escape}) {
        if (ImGui::IsKeyPressed(key)) {
            const size_t count = m_items.size();
            if (key == ImGuiKey_UpArrow) m_marked = (m_marked + count - 1) % count, m_scrolls = true;
            else if (key == ImGuiKey_DownArrow) m_marked = (m_marked + 1) % count, m_scrolls = true;
            else if (key == ImGuiKey_Escape) m_isRefused = true, m_hasList = false;
            else chosen = m_marked;
        }
        ImGui::SetKeyOwner(key, ImGui::GetID("##list"), ImGuiInputFlags_LockThisFrame);
    }
    size_t groups = 0;
    for (size_t i = 0; i < m_items.size(); ++i) groups += !m_items[i].group.empty() && (!i || m_items[i - 1].group != m_items[i].group);
    const float row = Px(metric::kMenuRow), pad = Px(metric::kGap), height = std::min(row * static_cast<float>(m_items.size() + groups) + 2 * pad, Px(kListHeight));
    ImGui::SetNextWindowPos({left, bottom - height - Px(metric::kGap)});
    ImGui::SetNextWindowSize({width, height});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetColorU32(ImGuiCol_PopupBg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    ImGui::Begin("##agent-list", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < m_items.size(); ++i) {
        const Item& item = m_items[i];
        if (!item.group.empty() && (!i || m_items[i - 1].group != item.group)) {
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            draw->AddText(GetFonts().body, TextPx(metric::kTinyText), {corner.x + Px(metric::kMargin), corner.y + Px(5)}, color::kFaint, item.group.c_str());
            ImGui::Dummy({0, row});
        }
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 from = ImGui::GetCursorScreenPos();
        const float wide = ImGui::GetContentRegionAvail().x, y = from.y + ImFloor((row - ImGui::GetFontSize()) / 2);
        if (ImGui::InvisibleButton("##item", {wide, row})) chosen = i;
        NameItem(item.name);
        if (ImGui::IsItemHovered() && ImGui::GetIO().MouseDelta.y != 0) m_marked = i;
        if (i == m_marked) {
            draw->AddRectFilled(from, {from.x + wide, from.y + row}, color::kSelection, Px(metric::kSmallCorner));
            if (std::exchange(m_scrolls, false)) ImGui::SetScrollHereY(0.5f);
        }
        const float text = from.x + Px(metric::kMargin + 24), end = from.x + wide - Px(metric::kMargin);
        draw->AddText({from.x + Px(metric::kMargin), y}, color::kMuted, item.icon);
        draw->AddText({text, y}, color::kText, item.name.c_str());
        const float detail = text + ImGui::CalcTextSize(item.name.c_str()).x + Px(metric::kWideMargin);
        ImGui::PushStyleColor(ImGuiCol_Text, color::kFaint);
        PushText(nullptr, metric::kSmallText);
        if (detail < end) ImGui::RenderTextEllipsis(draw, {detail, y + Px(1)}, {end, from.y + row}, end, item.detail.c_str(), nullptr, nullptr);
        ImGui::PopFont();
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    if (chosen && *chosen < m_items.size()) asked = Choose(assistant, Item(m_items[*chosen]));
    return asked;
}

// ─── The parts of the box ───────────────────────────────────────────────────

Composer::Asked Composer::DrawField(App& app, Assistant& assistant, float width) {
    Conversation& tab = assistant.Active();
    std::string& text = tab.draft.text;
    Asked asked;
    const ImVec2 padding{Px(10), Px(8)};
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, padding);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32_BLACK_TRANS);
    ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32_BLACK_TRANS); // the box shows by its edge that it has the keyboard
    const float line = ImGui::GetTextLineHeight(), wrap = width - 2 * padding.x - ImGui::GetStyle().ScrollbarSize;
    const std::string measured = text.ends_with('\n') || text.empty() ? text + " " : text;
    const float height = std::clamp(ImGui::CalcTextSize(measured.c_str(), nullptr, false, wrap).y, line, Px(kLongestField)) + 2 * padding.y;
    if (std::exchange(assistant.wantsFocus, false) || std::exchange(m_wantsFocus, false)) ImGui::SetKeyboardFocusHere();
    m_dropsTab = ImGui::IsKeyPressed(ImGuiKey_Tab);
    if (m_isActive && !m_hasList && m_dropsTab) {
        if (ImGui::GetIO().KeyShift) {
            if (tab.ProviderId() != "claude") {
                std::vector<ProviderModeInfo> modes = assistant.shared.ModesOf(tab.ProviderId());
                std::erase_if(modes, [](const ProviderModeInfo& mode) { return NeverAsks(mode.id, mode.name, mode.description); }); // only the menu chooses that
                const auto found = std::ranges::find(modes, tab.ModeToCome(), &ProviderModeInfo::id);
                const size_t next = found == modes.end() ? 0 : static_cast<size_t>(found - modes.begin()) + 1;
                tab.SetMode(modes.empty() ? "default" : modes[next % modes.size()].id);
            } else {
                const auto& modes = AgentModes();
                size_t next = static_cast<size_t>(&ModeOf(tab.Mode()) - modes.data());
                do next = (next + 1) % modes.size();
                while (NeverAsks(modes[next].id) || !HasMode(assistant, tab, modes[next].id)); // only the menu chooses the one that never asks
                tab.SetMode(modes[next].id);
            }
        } else if (text.empty() && !tab.Suggestion().empty()) {
            Change(text, {0, 0, tab.Suggestion()});
        }
    }
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_WordWrap | ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_NoHorizontalScroll;
    if (!GetSettings().On("agent.send-with-ctrl")) flags |= ImGuiInputTextFlags_CtrlEnterForNewLine;
    if (m_isActive) {
        // ImGui has its own copy of the text while it is being written, and Escape would bring back an older one.
        if (ImGuiInputTextState* state = ImGui::GetInputTextState(m_field); state && text != m_text) state->ReloadUserBufAndMoveToEnd();
        const bool leaves = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        ImGui::SetKeyOwner(ImGuiKey_Escape, m_field, ImGuiInputFlags_LockThisFrame);
        if (leaves && !m_wantsFocus) ImGui::ClearActiveID();
    } else if (text != m_text) {
        m_goesToEnd = true;
    }
    ImGui::PushID(&tab); // each conversation has its own undo
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const bool sends = ImGui::InputTextMultiline("##message", &text, {width, height}, flags, Callback, this);
    m_isActive = ImGui::IsItemActive(), m_field = ImGui::GetItemID(), m_text = text;
    if (m_isActive && std::exchange(m_goesToEnd, false) && !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) // ImGui would write at the place of before
        if (ImGuiInputTextState* state = ImGui::GetInputTextState(m_field)) state->ReloadUserBufAndMoveToEnd();
    ImGui::PopID();
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    if (text.empty()) {
        const std::string& suggestion = tab.Suggestion();
        const std::string hint = tab.IsWorking() ? "Queue another message..." : !suggestion.empty() ? suggestion + "  (Tab)" : tab.IsNew() ? "Ask for something in this project. / for commands, @ for files" : "Reply...";
        ImGui::PushStyleColor(ImGuiCol_Text, color::kFaint);
        ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), {from.x + padding.x, from.y + padding.y}, {from.x + width - padding.x, from.y + height}, from.x + width - padding.x, hint.c_str(), nullptr, nullptr);
        ImGui::PopStyleColor();
    }
    if (sends) asked = Send(app, assistant), m_wantsFocus = true;
    return asked;
}

void Composer::DrawModelMenu(App& app, Assistant& assistant) {
    if (!BeginMenuPopup("##model")) return;
    Conversation& tab = assistant.Active();
    auto installed = assistant.shared.InstalledProviders();
    std::erase_if(installed, [](const ProviderSpec* spec) { return IsOfPlan(spec->id); }); // they have their own part below
    if (installed.size() > 1) {
        ImGui::SeparatorText("Provider");
        for (const ProviderSpec* spec : installed)
            if (MenuEntry(spec->name.c_str(), tab.ProviderId() == spec->id ? icon::kCheck : "")) tab.SetProvider(spec->id), m_wantsFocus = true;
    }
    const bool isOther = tab.HasOtherModel();
    const Account* claude = assistant.shared.accounts.OfClaude(); // the one that a model of Claude goes back to
    const bool canGoBack = !isOther || (claude && claude->state != Account::State::Out);
    const std::vector<ModelChoice> models = ModelsOf(assistant, tab.ProviderId());
    const bool isOfPlan = IsOfPlan(tab.ProviderId());
    const ProviderSpec* claudeCode = assistant.shared.FindProvider("claude");
    if (!isOfPlan || (claudeCode && !claudeCode->program.empty())) {
        ImGui::SeparatorText(isOfPlan ? "Claude" : "Model");
        for (const ModelChoice& model : isOfPlan ? ModelsOf(assistant, "claude") : models) {
            const bool isChosen = !isOther && !isOfPlan && (model.value == tab.Model() || (tab.Model().empty() && model.value == "default"));
            if (MenuEntry(model.name.c_str(), isChosen ? icon::kCheck : "", nullptr, false, canGoBack)) {
                if (isOfPlan) tab.SetProvider("claude");
                if (!isOfPlan || tab.ProviderId() == "claude") assistant.UseModel(app, model.value == "default" ? "" : model.value), m_wantsFocus = true;
            }
            const std::string tip = model.detail + (isOfPlan ? TipOfChange(tab, "claude") : "");
            if (!tip.empty()) Tooltip(tip.c_str() + (tip.front() == '\n'));
        }
    }
    DrawPlanModels(app, assistant);
    if (tab.ProviderId() == "claude") {
        ModelService& others = assistant.shared.others;
        others.Want(); // to know if there is a key
        if (others.HasKey() || (isOther && tab.GoesOnWith().service == kOpenRouterAccount)) DrawOtherModels(app, assistant, m_otherModel);
        DrawRouterModels(app, assistant, m_routerModel);
    }
    const auto found = std::ranges::find_if(models, [&](const ModelChoice& model) { return model.value == tab.Model() || (tab.Model().empty() && (model.value == "default" || model.value.empty())); });
    if (!isOther && found != models.end() && !found->efforts.empty()) {
        ImGui::SeparatorText("How much it thinks");
        if (MenuEntry("As the model does by itself", tab.Effort().empty() ? icon::kCheck : "")) tab.SetEffort(""), m_wantsFocus = true;
        for (const std::string& effort : found->efforts) {
            std::string name = effort;
            name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
            if (MenuEntry(name.c_str(), tab.Effort() == effort ? icon::kCheck : "")) tab.SetEffort(effort), m_wantsFocus = true;
        }
    }
    ImGui::EndPopup();
}

void Composer::DrawModeMenu(Assistant& assistant) {
    if (!BeginMenuPopup("##mode")) return;
    Conversation& tab = assistant.Active();
    if (tab.ProviderId() != "claude") {
        for (const ProviderModeInfo& mode : assistant.shared.ModesOf(tab.ProviderId())) {
            const bool isChosen = mode.id == tab.Mode() || (tab.Mode().empty() && mode.id == "default");
            if (MenuEntryWithDetail(mode.name.c_str(), mode.description.c_str(), isChosen ? icon::kCheck : "", mode.id == "default" ? "Shift+Tab" : "")) tab.SetMode(mode.id), m_wantsFocus = true;
        }
        ImGui::EndPopup();
        return;
    }
    for (const AgentMode& mode : AgentModes()) {
        if (!HasMode(assistant, tab, mode.id)) continue;
        const bool isChosen = &mode == &ModeOf(tab.Mode());
        if (MenuEntryWithDetail(mode.name, mode.detail, isChosen ? icon::kCheck : "", std::string_view(mode.id) == "default" ? "Shift+Tab" : "")) tab.SetMode(mode.id), m_wantsFocus = true;
    }
    ImGui::EndPopup();
}

void Composer::DrawContext(Assistant& assistant, Asked& asked) {
    const ContextUse& context = assistant.Active().Context();
    ImGui::SameLine(0, Px(2));
    const ImVec2 from = ImGui::GetCursorScreenPos();
    const float size = Px(metric::kField);
    if (ImGui::InvisibleButton("##context", {size, size})) asked = {ChatCommand::Context, ""};
    Ring({from.x + size / 2, from.y + size / 2}, static_cast<float>(context.Share()));
    Tooltip(std::format("{:.0f}% of the memory of the model is used. Click for more", context.Share() * 100).c_str());
}

Composer::Asked Composer::DrawFooter(App& app, Assistant& assistant, float width) {
    Asked asked;
    Conversation& tab = assistant.Active();
    const float left = ImGui::GetCursorPosX(), pad = Px(kFooterPadding), top = ImGui::GetCursorPosY();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Px(2), 0));
    ImGui::SetCursorPosX(left + pad);
    if (FooterButton("add", icon::kPlus, "Attach files, or mention something of the project")) ImGui::OpenPopup("##add");
    PutMenuOverLast(false);
    if (BeginMenuPopup("##add")) {
        if (MenuEntry("Attach files...", icon::kImage)) asked.command = ChatCommand::AttachFile;
        if (MenuEntry("Attach a folder...", icon::kFolder)) asked.command = ChatCommand::AttachFolder;
        if (MenuEntry("Mention something of the project", icon::kFileText, "@")) OpenList(assistant, "@");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (FooterButton("slash", icon::kSquareSlash, "Commands")) OpenList(assistant, "/");
    ImGui::SameLine();
    std::string model = tab.HasOtherModel() ? NameOfOtherModel(tab.ModelOfOthers()) : NameOfModel(assistant, tab.Model());
    if (!tab.HasOtherModel() && !tab.Effort().empty()) model += "  " + tab.Effort();
    if (FooterButton("model", model, "The model, and how much it thinks") || std::exchange(m_opensModel, false)) ImGui::OpenPopup("##model");
    PutMenuOverLast(false, Px(kModelMenu));
    DrawModelMenu(app, assistant);

    const std::string modeTitle = TitleOfMode(assistant, tab.Mode());
    const char* modeIcon = tab.Mode() == "plan" ? icon::kListTodo : tab.Mode() == "acceptEdits" ? icon::kPencil : tab.Mode() == "bypassPermissions" ? icon::kTriangleAlert : icon::kShieldCheck;
    std::string modeText = Labeled(modeIcon, modeTitle);
    std::string size = tab.Size() > 0 ? ShortCount(tab.Size()) : "";
    const float send = Px(metric::kField);
    float ring = ShowsRing(tab) ? Px(34) : 0;
    ImGui::SameLine();
    // In a narrow group the icon alone says the mode, as the text would go under the button that sends, or leave no room for the size.
    if (ImGui::GetCursorPosX() + FooterWidth(modeText) + Px(8) + ring + (size.empty() ? 0 : FooterWidth(size) + Px(2)) > left + width - send - pad) modeText = modeIcon;
    const float right = send + FooterWidth(modeText) + Px(8);
    // What goes with the message by itself, in what is left between the two sides.
    const std::optional<Attachment> selection = assistant.Selection(app);
    if (!selection) assistant.hidesSelection = false;
    const bool attaches = GetSettings().On("agent.attach"), isHidden = !attaches || (selection && assistant.hidesSelection);
    const Document* document = assistant.WorkedOn(app);
    const std::string sees = Labeled(isHidden ? icon::kEyeOff : icon::kEye, selection ? std::format("{} selected", selection->name.substr(selection->name.rfind('/') == std::string::npos ? 0 : selection->name.rfind('/') + 1)) : document ? document->file : std::string());
    float room = left + width - right - pad - ImGui::GetCursorPosX() - ring;
    if (ring > 0 && !size.empty() && FooterWidth(size) > room && FooterWidth(size) <= room + ring) room += std::exchange(ring, 0.0f); // the size says more than the ring
    // The cost of a step gives way to the name of the file, and the name gives way to the size.
    if (const std::string cost = CostOfStep(tab); !size.empty() && FooterWidth(size + cost) + (document ? FooterWidth(sees) + Px(2) : 0) <= room) size += cost;
    if (FooterWidth(size) > room) size.clear();
    if (!size.empty()) room -= FooterWidth(size) + Px(2);
    if (document && room > Px(44)) {
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
        const std::string shown = FooterWidth(sees) <= room ? sees : isHidden ? icon::kEyeOff : icon::kEye;
        if (FooterButton("sees", shown, isHidden ? "The agent does not know what is open or selected. Click to tell it" : "The agent knows what is open and selected with each message. Click to keep it out", isHidden ? color::kFaint : color::kMuted)) {
            if (selection && attaches) assistant.hidesSelection = !assistant.hidesSelection;
            else GetSettings().layers.editor["agent.attach"] = !attaches;
        }
        ImGui::PopStyleVar();
    }
    if (!size.empty()) {
        ImGui::SameLine();
        if (FooterButton("size", size, SizeTip(tab).c_str(), color::kFaint)) asked = {ChatCommand::Context, ""};
    }
    if (ring > 0) DrawContext(assistant, asked);
    ImGui::SameLine();
    ImGui::SetCursorPos({std::max(ImGui::GetCursorPosX(), left + width - right - pad), top});
    const ImU32 modeTint = tab.Mode() == "plan" ? color::kCyan : tab.Mode() == "acceptEdits" ? color::kBlue : tab.Mode() == "bypassPermissions" ? color::kRed : color::kMuted;
    if (FooterButton("mode", modeText, "What it can do by itself  (Shift+Tab)", modeTint) || std::exchange(m_opensMode, false)) ImGui::OpenPopup("##mode");
    PutMenuOverLast(true);
    DrawModeMenu(assistant);

    ImGui::SetCursorPos({left + width - send - pad, top});
    const bool stops = (tab.IsWorking() || tab.IsAwaited()) && tab.draft.IsEmpty(), canSend = !tab.draft.IsEmpty() && assistant.HasProgram();
    const ImVec2 from = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!stops && !canSend);
    const bool pressed = ImGui::InvisibleButton("##send", {send, send});
    const bool isOver = ImGui::IsItemHovered();
    ImGui::EndDisabled();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(from, {from.x + send, from.y + send}, !stops && !canSend ? color::kSelection : isOver ? kSendHover : kSend, Px(5));
    if (stops) draw->AddRectFilled({from.x + send * 0.33f, from.y + send * 0.33f}, {from.x + send * 0.67f, from.y + send * 0.67f}, IM_COL32_WHITE, Px(1));
    else draw->AddText({from.x + (send - ImGui::CalcTextSize(icon::kArrowUp).x) / 2, from.y + ImFloor((send - ImGui::GetFontSize()) / 2)}, canSend ? IM_COL32_WHITE : color::kFaint, icon::kArrowUp);
    const std::string stop = tab.IsAwaited() ? "Stop waiting, which ends its work" : "Stop";
    Tooltip(stops ? (stop + (GetSettings().On("agent.escape-stops") ? "  (Esc)" : "")).c_str() : "Send  (Enter)");
    if (pressed && stops) tab.Stop();
    else if (pressed) asked = Send(app, assistant), m_wantsFocus = true;
    ImGui::PopStyleVar();
    ImGui::SetCursorPos({left, top + send + pad});
    ImGui::Dummy({0, 0});
    return asked;
}

Composer::Asked Composer::Draw(App& app, Assistant& assistant, PictureShelf& pictures, float width) {
    if (const auto picked = m_picked.Take()) Attach(app, assistant, *picked);
    if (const auto picked = m_pickedFolder.Take(); picked && !picked->empty()) Attach(app, assistant, {*picked});
    Asked asked;
    const auto keep = [&](Asked other) {
        if (other.command != ChatCommand::None) asked = std::move(other);
    };
    TakePasted(app, assistant);
    HandlePaste(app, assistant);
    FillList(app, assistant);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    if (m_hasList) keep(DrawList(assistant, from.x, from.y, width));

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2); // the box is behind, and its height is known only at the end
    draw->ChannelsSetCurrent(1);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0));
    const float left = ImGui::GetCursorPosX();
    std::vector<Attachment>& attachments = assistant.Active().draft.attachments;
    if (!attachments.empty()) {
        ImGui::SetCursorPos({left + Px(metric::kMargin), ImGui::GetCursorPosY() + Px(metric::kMargin)});
        if (const int removed = DrawAttachments(app, pictures, attachments, width - Px(2 * metric::kMargin), true); removed >= 0) attachments.erase(attachments.begin() + removed);
        ImGui::SetCursorPosX(left);
    }
    keep(DrawField(app, assistant, width));
    ImGui::SetCursorPosX(left);
    keep(DrawFooter(app, assistant, width));
    ImGui::PopStyleVar();
    const ImVec2 to{from.x + width, ImGui::GetCursorScreenPos().y};
    draw->ChannelsSetCurrent(0);
    draw->AddRectFilled(from, to, kBox, Px(metric::kLargeCorner));
    draw->AddRect(from, to, m_isActive ? color::kFaint : color::kLine, Px(metric::kLargeCorner));
    draw->ChannelsMerge();

    if (asked.command == ChatCommand::AttachFile) app.host.PickFiles(m_picked, L"Files", L"*.*"), asked = {};
    if (asked.command == ChatCommand::AttachFolder) app.host.PickFolder(m_pickedFolder), asked = {};
    if (asked.command == ChatCommand::Mention) OpenList(assistant, "@"), asked = {};
    if (asked.command == ChatCommand::Model || asked.command == ChatCommand::Effort) OpenModel(), asked = {};
    if (asked.command == ChatCommand::Mode) OpenMode(), asked = {};
    return asked;
}

std::string Composer::State() const {
    std::string items;
    if (m_hasList)
        for (size_t i = 0; i < std::min<size_t>(m_items.size(), 12); ++i) items += (i ? "," : "") + Quoted(m_items[i].name);
    return "\"agentList\":[" + items + "]";
}

} // namespace next
