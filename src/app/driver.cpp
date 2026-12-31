#include "app/driver.h"
#include "app/app.h"
#include "app/commands.h"
#include "app/panels.h"
#include "platform/clipboard.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/file_work.h"
#include "terminal/terminal.h"
#include "ui/emoji_font.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

/// Frames between two steps, enough for a popup to open or a panel to settle.
constexpr int kSettleFrames = 4;
constexpr double kLongestWait = 60;
constexpr double kLively = 0.05; // seconds after a change in which the frames hurry on, because some of them bring more, as those that read a terminal
constexpr int kMostFrames = 5000; // a longer wait keeps the window open for somebody else, and nobody counts its frames
constexpr size_t kLinesOfLog = 12;

/// `wanted` is a text of the state, or "name">=5 for a number that counts fast and may jump over the 5.
bool HasReached(const std::string& state, const std::string& wanted) {
    const size_t sign = wanted.find(">=");
    if (sign == std::string::npos) return state.contains(wanted);
    const std::string name = wanted.substr(0, sign) + ":";
    const size_t at = state.find(name);
    return at != std::string::npos && std::atof(state.c_str() + at + name.size()) >= std::atof(wanted.c_str() + sign + 2);
}

template <typename Items, typename Text>
std::string ListOf(const Items& items, Text text) {
    std::string list;
    for (const auto& item : items) list += (list.empty() ? "" : ",") + Quoted(text(item));
    return "[" + list + "]";
}

std::string PluginState(const App& app) {
    std::string text;
    for (const Plugin& plugin : app.plugins.all) text += std::format("{}{}:\"{}\"", text.empty() ? "" : ",", Quoted(plugin.id), StateName(plugin));
    return "{" + text + "}";
}

/// What is open around the document.
std::string PanelState(const App& app) {
    constexpr const char* kViews[] = {"files", "search", "changes", "pulls"};
    constexpr const char* kTabs[] = {"problems", "output", "terminal"};
    const Panels& panels = app.panels;
    return std::format("\"terminalKeys\":{},\"side\":\"{}\",\"bottom\":\"{}\",\"fileWork\":{}", Quoted(KeysText(*FindCommand("panel.terminal"))), panels.side ? kViews[static_cast<int>(panels.view)] : "none", panels.bottom ? kTabs[static_cast<int>(panels.tab)] : "none", GetFileWork().IsBusy());
}

/// The tree of the groups, with each group by its place from the left and the top: "row[1,column[2,3]]".
std::string LayoutOf(const GroupNode& node, const std::vector<int>& groups) {
    if (node.IsGroup()) return std::to_string(std::ranges::find(groups, node.group) - groups.begin() + 1);
    std::string text;
    for (const GroupNode& child : node.children) text += (text.empty() ? "" : ",") + LayoutOf(child, groups);
    return (node.isRow ? "row[" : "column[") + text + "]";
}

/// The groups of all windows: the tree of each window, the tabs of each group from the left and the top, and which one is active,
/// counted from 0.
std::string GroupState(const App& app) {
    const std::vector<int> groups = app.AllGroups();
    std::string tabs, windows;
    for (const int group : groups) {
        std::vector<std::string> names;
        for (const size_t tab : app.TabsOf(group)) names.push_back(app.documents[tab].Name());
        tabs += (tabs.empty() ? "" : ",") + ListOf(names, [](const std::string& name) { return name; });
    }
    for (const TabWindow& each : app.windows)
        windows += std::format("{}{{\"layout\":{},\"place\":[{:.0f},{:.0f},{:.0f},{:.0f}],\"maximized\":{},\"isReal\":{}}}", windows.empty() ? "" : ",", Quoted(LayoutOf(each.groups, groups)), each.left, each.top, each.width, each.height, each.isMaximized, each.handle != nullptr);
    return std::format("\"layout\":{},\"groups\":[{}],\"tabWindows\":[{}],\"activeGroup\":{}", Quoted(LayoutOf(app.groups, groups)), tabs, windows, std::ranges::find(groups, app.activeGroup) - groups.begin());
}

/// The settings that differ from the default, with the value in use.
std::string SettingsState() {
    std::string text;
    for (const SettingSection& section : GetSettings().Sections())
        for (const Setting& setting : section.settings) {
            const SettingValue& value = GetSettings().Value(setting.id);
            if (value == setting.standard) continue;
            const std::string* word = std::get_if<std::string>(&value);
            const bool* isOn = std::get_if<bool>(&value);
            text += (text.empty() ? "" : ",") + Quoted(setting.id) + ":" + (word ? Quoted(*word) : isOn ? (*isOn ? "true" : "false") : std::format("{:.10g}", std::get<double>(value)));
        }
    return "{" + text + "}";
}

/// Everything that a check can look at, as one line of JSON.
std::string StateOf(App& app) {
    const auto label = [](const std::string* text) { return text ? Quoted(*text) : std::string("null"); };
    const Document* document = app.ActiveDocument();
    // While a conversation is in front, the document that the person works with tells where its cursor is and what undo takes back.
    // The documents are the files; the conversations are in the groups.
    const Document* worked = app.chat.WorkedOn(app);
    const Editor* editor = document && document->IsChat() ? (worked ? worked->editor.get() : nullptr) : app.CurrentEditor();
    std::vector<std::string> files;
    for (const Document& each : app.documents)
        if (!each.IsChat()) files.push_back(each.Name());
    std::string text = std::format("{{\"folder\":{},\"document\":{},\"documents\":{},\"dirty\":{},\"undo\":{},\"redo\":{}", Quoted(app.HasFolder() ? app.ProjectName() : ""), document ? Quoted(document->Name()) : "null",
                                   ListOf(files, [](const std::string& name) { return name; }), editor && editor->IsDirty(), label(editor ? editor->UndoLabel() : nullptr), label(editor ? editor->RedoLabel() : nullptr));
    text += "," + PanelState(app) + "," + GroupState(app) + ",\"plugins\":" + PluginState(app) + ",\"settings\":" + SettingsState();
    text += std::format(",\"branch\":{},\"changes\":{},{}", Quoted(app.git.State().branch), app.git.State().changes.size(), app.ssh.State());
    text += ",\"pulls\":" + app.pulls.State();
    text += std::format(",\"unsaved\":{},\"asks\":{},\"crashReport\":{},\"lookedBack\":{}", ListOf(app.Unsaved(), [](const std::string& name) { return name; }), app.leaving.has_value(), app.crash ? Quoted(app.crash->where) : "null", app.hasLookedBack);
    const size_t first = app.log.size() - std::min(app.log.size(), kLinesOfLog);
    text += std::format(",\"log\":{},\"lines\":{}", Quoted(app.log.empty() ? "" : app.log.back().text), ListOf(std::vector(app.log.begin() + static_cast<std::ptrdiff_t>(first), app.log.end()), [](const LogLine& line) { return line.text; }));
    text += std::format(",\"emoji\":{{\"open\":{},\"drawn\":{},\"coloured\":{}}}", CountEmoji().isOpen, CountEmoji().drawn, CountEmoji().coloured);
    if (const auto place = app.host.Place()) text += std::format(",\"window\":[{},{},{},{}],\"maximized\":{}", place->left, place->top, place->right, place->bottom, place->isMaximized);
    if (const std::string agent = app.chat.State(app); !agent.empty()) text += "," + agent;
    if (IsInFront(app, BottomTab::Terminal)) text += "," + ShellState();
    if (const std::string storage = app.storagePage.State(); !storage.empty()) text += "," + storage;
    text += ",\"servers\":" + app.servers.State() + ",\"rename\":" + app.servers.rename.State();
    if (const std::string own = editor ? editor->State() : ""; !own.empty()) text += "," + own;
    return text + "}";
}

void PrintError(const std::string& problem) { std::printf("{\"error\":%s}\n", Quoted(problem).c_str()); }

} // namespace

Driver::Driver(std::vector<std::string> steps) : m_steps(std::move(steps)) { NoteItems(); }

void Driver::Start(App& app, const std::string& step) {
    const size_t end = std::min(step.find(' '), step.size());
    const std::string verb = step.substr(0, end), rest = step.substr(std::min(step.find_first_not_of(' ', end), step.size()));
    std::string problem;
    if (Hands::Knows(verb)) problem = m_hands.Begin(step);
    else if (verb == "run") problem = RunCommand(app, rest) ? "" : "command not available: " + rest;
    else if (verb == "open") app.OpenText(rest);
    else if (verb == "break") CrashOnPurpose(rest);
    else if (verb == "hang") HangOnPurpose(std::atoi(rest.c_str()));
    else if (verb == "shot") app.host.CaptureTo(rest);
    else if (verb == "place") app.host.AnswerPlace(rest.empty() ? std::filesystem::path() : app.Resolve(rest)); // without one the person gives up
    else if (verb == "lose-card") app.host.LoseCard();
    else if (verb == "keyboard") problem = app.host.UseKeyboard(std::strtoul(rest.c_str(), nullptr, 16)) ? "" : "there is no keyboard " + rest;
    else if (verb == "scan") app.host.PressWithCtrl(std::strtoul(rest.c_str(), nullptr, 16));
    else if (verb == "copied") GiveFiles({app.Resolve(rest)}, false, app.host.Window()); // as if in the Explorer of Windows
    else if (verb == "hold-clipboard") HoldClipboard(std::atoi(rest.c_str())); // as another program does
    else if (verb == "wait") m_wait = std::atoi(rest.c_str());
    else if (verb == "later") ImGui::GetCurrentContext()->Time += std::atof(rest.c_str());
    else if (verb == "until") m_until = rest, m_changed = ImGui::GetTime(), m_giveUp = m_changed + kLongestWait;
    else if (verb == "watch") m_watched = rest, m_hasSeenIt = false;
    else if (verb == "see") m_see = rest, m_changed = ImGui::GetTime(), m_giveUp = m_changed + kLongestWait;
    else if (verb == "state") std::printf("%s\n", StateOf(app).c_str());
    else if (verb == "frames") PrintFrames();
    else if (verb == "names") std::printf("{\"names\":%s}\n", ItemNames().c_str());
    else problem = "unknown step: " + step;
    if (!problem.empty()) PrintError(problem);
    std::fflush(stdout);
}

void Driver::PrintFrames() {
    std::ranges::sort(m_took);
    const double now = ImGui::GetTime();
    std::printf("{\"frames\":%zu,\"seconds\":%.2f,\"longest\":%.1f,\"middle\":%.2f}\n", m_took.size(), now - m_tookSince, m_took.empty() ? 0 : m_took.back(), m_took.empty() ? 0 : m_took[m_took.size() / 2]);
    m_took.clear();
    m_tookSince = now;
}

void Driver::Advance(App& app) {
    m_rests = false;
    if (!m_watched.empty() && !m_hasSeenIt) m_hasSeenIt = HasReached(StateOf(app), m_watched);
    if (m_hands.Advance()) return void(m_wait = kSettleFrames);
    if (const std::string problem = m_hands.TakeProblem(); !problem.empty()) PrintError(problem);
    if (m_wait-- > 0) return void(m_rests = m_wait > kMostFrames);
    if (!m_until.empty() || !m_see.empty()) {
        std::string state = m_until.empty() ? "" : StateOf(app);
        if ((!m_until.empty() && !(m_hasSeenIt && m_until == m_watched) && !HasReached(state, m_until)) || (!m_see.empty() && !FindItem(m_see))) {
            const double now = ImGui::GetTime();
            if (state != m_state) m_state = std::move(state), m_changed = now;
            if (now < m_giveUp) return void(m_rests = now - m_changed > kLively);
            PrintError("never saw " + m_until + m_see);
        }
        m_until.clear(), m_see.clear();
    }
    if (m_next == m_steps.size()) return app.host.CloseNow();
    m_wait = kSettleFrames;
    Start(app, m_steps[m_next++]);
}

} // namespace next
