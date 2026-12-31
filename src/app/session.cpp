#include "app/session.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "code/editor_picture.h"
#include "code/editor_preview.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "remote/keepers.h"
#include "remote/kept_pipe.h"
#include "settings/settings.h"
#include "terminal/terminal.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <imgui.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kLookEvery = 1;
/// Milliseconds that a window which closes waits for its turn to write.
constexpr unsigned long kLastTurn = 2000;
constexpr size_t kMostRecent = 12;
constexpr const char* kRecentFile = "recent.json";

/// Name of the file of a folder: its own name to read, and a number of the whole path to tell two of them apart.
std::string FileOf(const fs::path& folder) {
    if (folder.empty()) return "no-folder.json";
    std::string path = PathText(folder.lexically_normal());
    std::ranges::transform(path, path.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    uint64_t number = 14695981039346656037ull; // FNV-1a, the same on every run
    for (const char letter : path) number = (number ^ static_cast<unsigned char>(letter)) * 1099511628211ull;
    return std::format("{}-{:016x}.json", folder.has_filename() ? PathText(folder.filename()) : "drive", number);
}

Json PlaceOf(Position place) { return Json::array({place.line, place.column}); }

/// A group as {"group", "active"}, a branch as {"row" or "column": [children], "shares": [...]}.
Json TreeOf(const GroupNode& node) {
    if (node.IsGroup()) return {{"group", node.group}, {"active", node.active}};
    Json children = Json::array(), shares = Json::array();
    for (size_t i = 0; i < node.children.size(); ++i) children.push_back(TreeOf(node.children[i])), shares.push_back(ShortNumber(node.shares[i]));
    return {{node.isRow ? "row" : "column", std::move(children)}, {"shares", std::move(shares)}};
}

GroupNode TreeFrom(const Json& json) {
    GroupNode node;
    if (json.contains("group")) {
        node.group = std::max(json.at("group").get<int>(), 1);
        node.active = json.value("active", "");
        return node;
    }
    node.isRow = json.contains("row");
    for (const Json& child : json.at(node.isRow ? "row" : "column")) node.children.push_back(TreeFrom(child));
    for (const Json& share : json.value("shares", Json::array())) node.shares.push_back(share.get<float>());
    if (node.children.empty()) throw Json::other_error::create(501, "a branch of the groups is empty", nullptr);
    return node;
}
Position PlaceFrom(const Json& json) { return {json.at(0).get<int>(), json.at(1).get<int>()}; }

/// Where a panel of a mod goes when it comes back.
Json PlaceOf(const std::string& name, const PanelPlace& place) {
    Json json{{"name", name}, {"closed", place.isClosed}};
    if (place.group) json.update({{"group", place.group}, {"front", place.wasFront}, {"tabs", place.tabs}, {"groups", TreeOf(place.groups)}});
    return json;
}

PanelPlace PanelPlaceFrom(const Json& json) {
    PanelPlace place;
    place.isClosed = json.value("closed", false);
    if (!json.contains("group")) return place;
    place.groups = TreeFrom(json.at("groups"));
    SettleTree(place.groups);
    place.group = json.at("group").get<int>(), place.wasFront = json.value("front", false);
    place.tabs = json.value("tabs", std::vector<std::string>());
    return place;
}

/// A keeper still has a program of these terminals, and it is none of `taken`.
bool HasProgram(const Json& terminals, const Json& taken = Json::array()) {
    return std::ranges::any_of(terminals.at("list"), [&](const Json& each) {
        const std::string keeper = each.value("keeper", "");
        return !keeper.empty() && !std::ranges::any_of(taken, [&](const Json& own) { return own.value("keeper", "") == keeper; }) && KeptPipe::IsThere(keeper);
    });
}

/// The terminals of each window that has this folder, first those of the one that wrote last.
std::vector<Json> TerminalsByWindow(Json terminals) {
    std::vector<Json> all;
    const Json others = terminals.value("others", Json::array());
    terminals.erase("others");
    all.push_back(std::move(terminals));
    all.insert(all.end(), others.begin(), others.end());
    return all;
}

/// The terminals that other windows wrote to this file and whose programs go on: without their names nobody would find them again.
Json TerminalsOfOthers(const std::string& text, const Json& own) {
    Json others = Json::array();
    try {
        for (Json& each : TerminalsByWindow(Json::parse(text).at("terminals")))
            if (each.value("born", "") != OwnBirth() && HasProgram(each, own.at("list"))) others.push_back(std::move(each));
    } catch (const Json::exception&) {
        // A file from before the terminals, or none, has nothing of others.
    }
    return others;
}

Json Describe(App& app, const std::optional<WindowPlace>& window) {
    Json session;
    if (window) session["window"] = {{"place", {window->left, window->top, window->right, window->bottom}}, {"maximized", window->isMaximized}};
    const Panels& panels = app.panels;
    session["panels"] = {{"side", panels.side},
                         {"bottom", panels.bottom},
                         {"view", static_cast<int>(panels.view)},
                         {"tab", static_cast<int>(panels.tab)},
                         {"sideWidth", ShortNumber(panels.sideWidth)},
                         {"bottomHeight", ShortNumber(panels.bottomHeight)}};
    session["groups"] = TreeOf(app.groups);
    session["activeGroup"] = app.activeGroup;
    session["openFolders"] = app.openFolders;
    session["active"] = app.activeDocument;
    session["tabs"] = Json::array();
    for (const Document& document : app.documents) {
        Json tab{{"name", document.Name()}, {"group", document.group}};
        if (const CodeEditor* code = dynamic_cast<const CodeEditor*>(document.editor.get())) {
            const CodeState state = code->Keep();
            tab["cursor"] = PlaceOf(state.cursor);
            if (state.anchor != state.cursor) tab["anchor"] = PlaceOf(state.anchor);
            tab["scroll"] = ShortNumber(state.scroll);
            if (state.unsaved) tab["unsaved"] = *state.unsaved, tab["version"] = state.version;
        } else if (const PreviewEditor* preview = dynamic_cast<const PreviewEditor*>(document.editor.get())) {
            tab["scroll"] = ShortNumber(preview->FirstLine());
        } else if (const PictureEditor* picture = dynamic_cast<const PictureEditor*>(document.editor.get())) {
            if (const PicturePlace place = picture->Keep(); place.zoom > 0) tab["zoom"] = place.zoom, tab["place"] = {place.x, place.y};
        } else if (!document.kept.empty()) {
            tab.update(Json::parse(document.kept)); // a tab that was not looked at since the start keeps what it had
        }
        session["tabs"].push_back(std::move(tab));
    }
    for (const auto& [name, place] : app.panelPlaces) session["panelsAway"].push_back(PlaceOf(name, place));
    session["terminals"] = KeepTerminals();
    return session;
}

} // namespace

std::vector<fs::path> SessionStore::Recent() const {
    std::vector<fs::path> folders;
    if (m_store.empty()) return folders;
    const Json list = Json::parse(ReadFile(m_store / kRecentFile), nullptr, false);
    if (!list.is_array()) return folders;
    std::error_code problem;
    for (const Json& folder : list)
        if (folder.is_string() && fs::is_directory(PathFrom(folder.get<std::string>()), problem)) folders.push_back(PathFrom(folder.get<std::string>()));
    return folders;
}

void SessionStore::Remember(const fs::path& folder) const {
    if (m_store.empty() || folder.empty()) return;
    std::vector<fs::path> folders = Recent();
    std::erase(folders, folder);
    folders.insert(folders.begin(), folder);
    if (folders.size() > kMostRecent) folders.resize(kMostRecent);
    Json list = Json::array();
    for (const fs::path& each : folders) list.push_back(PathText(each));
    WriteWhole(m_store / kRecentFile, JsonText(list));
}

void SessionStore::Open(const fs::path& folder) {
    if (m_store.empty()) return;
    m_file = m_store / "sessions" / PathFrom(FileOf(folder));
    m_text = ReadFile(m_file);
    const Json session = Json::parse(m_text, nullptr, false);
    if (!session.is_object() || !session.contains("window")) return;
    try {
        const Json &window = session["window"], &place = window.at("place");
        m_window = WindowPlace{place.at(0).get<int>(), place.at(1).get<int>(), place.at(2).get<int>(), place.at(3).get<int>(), window.at("maximized").get<bool>()};
    } catch (const Json::exception&) {
        m_window.reset();
    }
}

void SessionStore::Restore(App& app) const {
    const Json session = Json::parse(m_text, nullptr, false);
    if (!session.is_object()) return;
    try {
        const Json& saved = session.at("panels");
        Panels panels;
        panels.side = saved.value("side", panels.side), panels.bottom = saved.value("bottom", panels.bottom);
        panels.view = static_cast<SideView>(std::clamp(saved.value("view", 0), 0, static_cast<int>(SideView::Pulls)));
        panels.tab = static_cast<BottomTab>(std::clamp(saved.value("tab", 2), 0, static_cast<int>(BottomTab::Terminal)));
        panels.sideWidth = saved.value("sideWidth", panels.sideWidth), panels.bottomHeight = saved.value("bottomHeight", panels.bottomHeight);
        app.panels = panels;
        app.openFolders = session.value("openFolders", std::set<std::string>());
        // The groups come first, so that each tab goes back to its own. A session from before the groups has one.
        GroupNode tree;
        if (session.contains("groups")) tree = TreeFrom(session["groups"]), SettleTree(tree);
        const std::vector<int> groups = GroupsOf(tree);
        app.groups = tree;
        ++app.groupsVersion;
        for (const Json& panel : session.value("panelsAway", Json::array())) app.panelPlaces[panel.at("name").get<std::string>()] = PanelPlaceFrom(panel);
        const size_t active = session.value("active", size_t{0});
        std::string activeName;
        for (size_t i = 0; i < session.at("tabs").size(); ++i) {
            const Json& tab = session["tabs"][i];
            const std::string name = tab.at("name").get<std::string>();
            const int before = tab.value("group", groups.front()), group = std::ranges::contains(groups, before) ? before : groups.front();
            // A file that is gone still has its text when that was not saved.
            if (!app.OpenDocument(name, group) && !(tab.contains("unsaved") && app.OpenMissing(name, group))) continue;
            if (i == active) activeName = name;
            Json kept = tab;
            kept.erase("name"), kept.erase("group"); // it can go to another one before it is looked at
            app.ActiveDocument()->kept = kept.dump();
            if (tab.contains("unsaved")) app.ActiveEditor(); // it has to be known as not saved
        }
        if (!session.contains("groups")) tree.active = activeName; // a session from before the groups has only the place of its front tab
        // Each group shows the tab that it showed, and the groups whose tabs are all gone go away.
        for (const int group : groups) {
            if (GroupNode* node = FindGroup(app.groups, group)) node->active = FindGroup(tree, group)->active;
            app.DropEmptyGroup(group);
        }
        app.activeGroup = session.value("activeGroup", app.activeGroup);
        app.SettleGroups();
        if (session.contains("terminals")) {
            // The programs of a window that is gone wait for the next one. Those of a window that is still there are its own.
            const std::vector<Json> windows = TerminalsByWindow(session["terminals"]);
            const auto left = std::ranges::find_if(windows, [](const Json& each) { return HasProgram(each) && !IsAnotherWindow(each.value("window", 0UL), each.value("born", "")); });
            RestoreTerminals(app, left != windows.end() ? *left : windows.front());
        }
    } catch (const Json::exception& problem) {
        app.Log(LogLevel::Warning, "Session", std::string("The session of before could not be read whole: ") + problem.what());
    }
}

bool SessionStore::Follow(App& app, double time, bool now) {
    if (m_file.empty() || (!now && time < m_nextLook)) return false;
    m_nextLook = time + kLookEvery;
    if (const std::optional<WindowPlace> place = app.host.Place()) m_window = place;
    // Where the window is when the editor closes or restarts, so that the log tells if the next start put it in the same place.
    if (now && m_window && m_window != m_logged) WriteLog("info", "Session", "Window kept at " + PlaceText(*m_window)), m_logged = m_window;
    Json session = Describe(app, m_window);
    std::string text = JsonText(session);
    if (text == m_text) return true;
    std::optional<FileTurn> turn;
    if (Json& own = session["terminals"]; GetSettings().On("keep.programs") || own.contains("born")) {
        // Another window with this folder writes the same file. When it is not the turn of this one, it tries again in a second.
        turn.emplace(m_file, now ? kLastTurn : 0);
        if (!turn->IsMine() && !now) return false;
        if (Json others = TerminalsOfOthers(ReadFile(m_file), own); !others.empty()) own["others"] = std::move(others);
    }
    if (const std::string problem = WriteWhole(m_file, turn ? JsonText(session) : text); !problem.empty()) {
        if (problem != m_problem) app.Log(LogLevel::Warning, "Session", "The session was not written: " + problem);
        m_problem = problem;
        return false;
    }
    m_problem.clear();
    m_text = std::move(text);
    return true;
}

std::string PlaceText(const WindowPlace& place) {
    return std::format("left {}, top {}, right {}, bottom {}{}", place.left, place.top, place.right, place.bottom, place.isMaximized ? ", maximized" : "");
}

void RestoreEditor(const std::string& kept, Editor& editor) {
    CodeEditor* code = dynamic_cast<CodeEditor*>(&editor);
    PreviewEditor* preview = dynamic_cast<PreviewEditor*>(&editor);
    PictureEditor* picture = dynamic_cast<PictureEditor*>(&editor);
    const Json tab = code || preview || picture ? Json::parse(kept, nullptr, false) : Json();
    if (!tab.is_object()) return;
    try {
        if (preview) return preview->ScrollTo(tab.value("scroll", 0.0f));
        if (picture) return tab.contains("zoom") ? picture->Restore({tab["zoom"].get<float>(), tab.at("place").at(0).get<float>(), tab.at("place").at(1).get<float>()}) : void();
        CodeState state;
        if (tab.contains("cursor")) state.cursor = state.anchor = PlaceFrom(tab["cursor"]);
        if (tab.contains("anchor")) state.anchor = PlaceFrom(tab["anchor"]);
        state.scroll = tab.value("scroll", 0.0f);
        if (tab.contains("unsaved")) state.unsaved = tab["unsaved"].get<std::string>(), state.version = tab.value("version", "");
        code->Restore(state);
    } catch (const Json::exception&) {
        // Only the place in the file is lost.
    }
}

} // namespace next
