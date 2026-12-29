#include "mods/mods.h"
#include "app/app.h"
#include "app/commands.h"
#include "code/editor_code.h"
#include "mods/interpreter.h"
#include "mods/mod_files.h"
#include "mods/mod_module.h"
#include "mods/mod_version.h"
#include "mods/python_api.h"
#include "platform/files.h"
#include "platform/host.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui_internal.h>

namespace next {
namespace {

constexpr double kLookEvery = 0.5;
/// The window is on the screen before Python starts.
constexpr int kFirstFrame = 5;
constexpr const char* kFolderOfMods = ".nexteditor/mods";
constexpr float kPanelWidth = 320, kPanelHeight = 340, kPanelStep = 28;
/// In front of the title of a panel, in the id of the command that shows it.
constexpr const char* kPanelMark = "/panel/";

/// The name of a mod is the one of a file, so it has no "/" and no ":".
std::string PanelName(const Mod& mod, const std::string& title) { return std::format("{}{}{}/{}", kPanelDocument, mod.place == PluginPlace::Folder ? "folder:" : "", mod.name, title); }

/// Folder with the mods of a place, as the path of a document. Empty when there is no such place now.
std::string RootOf(const App& app, PluginPlace place) {
    if (!kHasMods) return {};
    if (place == PluginPlace::Folder) return app.HasFolder() ? kFolderOfMods : "";
    const std::filesystem::path& settings = GetSettings().Path(SettingLayer::Editor);
    return settings.empty() ? "" : PathText(settings.parent_path() / "mods");
}

double MillisecondsSince(std::chrono::steady_clock::time_point start) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); }

double Patience() { return GetSettings().Number("mods.patience"); }

/// What a mod left open in ImGui when it failed is closed, and its mistakes do not stop the editor.
class DrawingGuard {
public:
    DrawingGuard() : m_before(ImGui::GetIO()) {
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigErrorRecoveryEnableAssert = io.ConfigErrorRecoveryEnableDebugLog = io.ConfigErrorRecoveryEnableTooltip = false;
        ImGui::ErrorRecoveryStoreState(&m_state);
    }
    ~DrawingGuard() {
        ImGui::ErrorRecoveryTryToRecoverState(&m_state);
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigErrorRecoveryEnableAssert = m_before.asserts, io.ConfigErrorRecoveryEnableDebugLog = m_before.logs, io.ConfigErrorRecoveryEnableTooltip = m_before.tooltips;
    }
    DrawingGuard(const DrawingGuard&) = delete;
    DrawingGuard& operator=(const DrawingGuard&) = delete;

private:
    struct Before {
        explicit Before(const ImGuiIO& io) : asserts(io.ConfigErrorRecoveryEnableAssert), logs(io.ConfigErrorRecoveryEnableDebugLog), tooltips(io.ConfigErrorRecoveryEnableTooltip) {}
        bool asserts, logs, tooltips;
    } m_before;
    ImGuiErrorRecoveryState m_state;
};

void EndRequest(App& app, ModRequest& request) {
    if (request.call.cleanup) request.call.cleanup(app);
    request.call.cleanup = nullptr;
}

} // namespace

struct Mods::Seen {
    std::vector<std::string> files;
    std::string document;
    Position cursor, anchor;
    int revision = 0;
};

const char* StateName(const Mod& mod) {
    constexpr const char* kStates[] = {"off", "running", "failed"};
    return mod.isAllowed ? kStates[static_cast<int>(mod.state)] : "waiting";
}

std::string PanelTitle(std::string_view name) { return std::string(name.substr(name.find('/') + 1)); }

Mods::Mods() = default;
Mods::~Mods() {
    if (!HasPython()) return;
    const PythonTurn turn;
    all.clear();
}

void Mods::Open(App& app) {
    m_app = &app;
    const std::filesystem::path& settings = GetSettings().Path(SettingLayer::Editor);
    m_permissions.Open(settings.empty() ? settings : settings.parent_path() / "allowed-plugins.json");
}

// ─── The list ───────────────────────────────────────────────────────────────

Mod* Mods::Find(std::string_view path) {
    const auto found = std::ranges::find(all, path, &Mod::path);
    return found == all.end() ? nullptr : &*found;
}

std::string Mods::Folder(const App& app) const {
    const std::string own = RootOf(app, PluginPlace::User);
    return own.empty() ? RootOf(app, PluginPlace::Folder) : own;
}

void Mods::Look(App& app) {
    if (ImGui::GetTime() < m_nextLook) return;
    m_nextLook = ImGui::GetTime() + kLookEvery;
    // After a crash the person decides, because a mod may have caused it.
    const bool startsAlone = !m_isFirstLook || (GetSettings().On("mods.start") && !app.crash);
    std::set<std::string> found;
    bool hasNew = false;
    for (const PluginPlace place : {PluginPlace::Folder, PluginPlace::User}) {
        const std::string root = RootOf(app, place);
        if (root.empty()) continue;
        for (const ModFile& file : ReadMods(app.Resolve(root))) {
            const std::string path = root + "/" + PathText(file.path.filename());
            found.insert(path);
            Mod* mod = Find(path);
            if (mod && mod->filesVersion == file.version) continue;
            if (!mod) {
                const std::optional<bool> isOn = m_permissions.Of(app.Resolve(path));
                mod = &all.emplace_back();
                mod->name = file.name, mod->place = place, mod->path = path;
                mod->isAllowed = place == PluginPlace::User || isOn;
                mod->enabled = isOn.value_or(place == PluginPlace::User) && startsAlone;
                hasNew = true;
                if (!mod->isAllowed) app.Notify(LogLevel::Info, "Mods", file.name + " waits for you to allow it, in Plugins");
            }
            mod->code = file.code == file.path ? path : path + "/" + PathText(file.code.filename());
            mod->filesVersion = file.version;
            mod->hasToLoad = mod->enabled;
        }
    }
    if (m_isFirstLook && app.crash && !all.empty()) app.Notify(LogLevel::Warning, "Mods", "The editor closed by an error, so the mods wait. Turn them on in Plugins");
    m_isFirstLook = false;
    for (Mod& mod : all)
        if (!found.contains(mod.path)) Unload(app, mod);
    std::erase_if(all, [&](const Mod& mod) { return !found.contains(mod.path); });
    if (hasNew) std::ranges::sort(all, {}, &Mod::name);
}

void Mods::SetEnabled(App& app, Mod& mod, bool enabled) {
    mod.enabled = enabled;
    mod.isAllowed = true;
    mod.hasToLoad = true;
    if (const std::string problem = m_permissions.Set(app.Resolve(mod.path), enabled); !problem.empty()) app.Notify(LogLevel::Warning, "Mods", "What you allowed counts only until the editor closes: " + problem);
}

void Mods::ReloadAll() {
    for (Mod& mod : all) mod.hasToLoad = mod.enabled;
    m_nextLook = 0;
}

void Mods::FileSaved(const std::string& path) {
    m_nextLook = 0;
    if (HasPython()) m_saved.push_back(path);
}

void Mods::Make(App& app) {
    const std::string root = Folder(app);
    std::filesystem::path file;
    if (const std::string problem = WriteNewMod(app.Resolve(root), app.ProgramFile("python/mods/example_mod.py"), file); !problem.empty()) return app.Notify(LogLevel::Error, "Mods", "The mod was not made: " + problem);
    const std::string path = root + "/" + PathText(file.filename());
    if (root == RootOf(app, PluginPlace::Folder)) m_permissions.Set(app.Resolve(path), true); // the person asked for this one
    m_nextLook = 0;
    app.OpenText(path);
}

void Mods::OpenFolder(App& app) const {
    const std::filesystem::path folder = app.Resolve(Folder(app));
    std::error_code problem;
    std::filesystem::create_directories(folder, problem);
    app.host.OpenFolder(folder);
}

// ─── Versions ───────────────────────────────────────────────────────────────

void Mods::Load(App& app, Mod& mod) {
    mod.error.clear(), mod.errorPath.clear(), mod.errorLine = 0;
    if (!HasPython() && m_pythonProblem.empty()) {
        const auto start = std::chrono::steady_clock::now();
        m_pythonProblem = StartPython(app.ProgramFile("python/runtime"), app.ProgramFile("python/mods"));
        WriteLog("info", "Mods", std::format("Python started in {:.0f} ms", MillisecondsSince(start)));
    }
    if (!m_pythonProblem.empty()) {
        mod.state = ModState::Failed, mod.error = m_pythonProblem;
        return app.Notify(LogLevel::Error, "Mods", m_pythonProblem);
    }
    const PythonTurn turn;
    const auto start = std::chrono::steady_clock::now();
    const std::shared_ptr<ModVersion> version = std::make_shared<ModVersion>(), before = mod.version;
    version->memory = PyRef::Take(mod.memory ? PyDict_Copy(mod.memory.Get()) : PyDict_New()); // a version that fails changes nothing of it
    const bool isNew = !before;
    mod.version = version;
    const bool isRunning = Call(app, mod, HostFunction("load"), FromAll(FromText((mod.place == PluginPlace::User ? "mod_" : "folder_mod_") + mod.name), FromText(PathText(app.Resolve(mod.code)))), ModPlace::Nowhere);
    mod.isStuck = false;
    mod.version = before;
    NoteColorChange();
    if (!isRunning) {
        for (ModRequest& request : version->requests) EndRequest(app, request);
        mod.isOldVersion = before != nullptr;
        mod.state = before ? ModState::Running : ModState::Failed;
        return;
    }
    Unload(app, mod);
    mod.version = version;
    mod.memory = version->memory;
    mod.state = ModState::Running;
    mod.isOldVersion = false;
    app.Log(LogLevel::Info, "Mods", std::format("{} is running{}, read in {:.1f} ms", mod.name, isNew ? "" : " in its new version", MillisecondsSince(start)));
}

void Mods::Unload(App& app, Mod& mod) {
    if (!mod.version) return;
    if (!mod.isStuck)
        for (size_t i = 0; i < mod.version->listeners.size(); ++i)
            if (mod.version->listeners[i].name == "unload") Call(app, mod, mod.version->listeners[i].run, FromAll(), ModPlace::Nowhere);
    for (ModRequest& request : mod.version->requests) EndRequest(app, request);
    for (const std::filesystem::path& picture : mod.version->pictures) app.host.Forget(picture);
    mod.version.reset();
    NoteColorChange();
}

void Mods::GiveColors() {
    std::map<std::string, ImU32> colors;
    for (const Mod& mod : all)
        if (mod.version)
            for (const auto& [name, value] : mod.version->colors) colors[name] = value;
    SetThemeColors(colors);
}

// ─── Calls ──────────────────────────────────────────────────────────────────

bool Mods::Call(App& app, Mod& mod, const PyRef& function, const PyRef& arguments, ModPlace place) {
    const std::shared_ptr<ModVersion> version = mod.version; // it stays until the call ends
    const ModRuns runs({app, mod, *version, place});
    const Outcome outcome = CallWatched(function.Get(), arguments, Patience());
    if (!outcome.error) return true;
    Report(app, mod, outcome.error, outcome.tookTooLong);
    return false;
}

void Mods::Report(App& app, Mod& mod, const PyRef& error, bool tookTooLong) {
    std::string text = "Something went wrong, and the error has no text", path = mod.code;
    int line = 0;
    const Outcome described = CallWatched(HostFunction("describe").Get(), FromAll(error, FromText(PathText(app.Resolve(mod.path)))), Patience());
    if (described.result) {
        const std::vector<PyRef> parts = ToItems(described.result.Get());
        text = ToText(parts[0].Get());
        if (const std::string file = ToText(parts[1].Get()); !file.empty()) path = app.Relative(PathFrom(file));
        line = static_cast<int>(ToNumber(parts[2].Get()));
    }
    if (tookTooLong) text = std::format("It did not come back in {:g} s, so it was stopped until the file is saved again", Patience()), mod.isStuck = true;
    if (mod.error.empty()) mod.error = text, mod.errorPath = path, mod.errorLine = line;
    app.Notify(LogLevel::Error, "Mods", std::format("{}{}: {}", path.substr(path.rfind('/') + 1), line ? std::format(":{}", line) : "", text), path, line);
}

void Mods::Tell(App& app, std::string_view event, const PyRef& arguments, ModPlace place) {
    for (Mod& mod : all) {
        if (!mod.version || mod.isStuck) continue;
        const std::shared_ptr<ModVersion> version = mod.version;
        const size_t count = version->listeners.size(); // the ones that this call adds wait for the next time
        for (size_t i = 0; i < count && !mod.isStuck; ++i) {
            if (version->listeners[i].name != event || version->listeners[i].isStopped) continue;
            const PyRef function = version->listeners[i].run;
            if (!Call(app, mod, function, arguments, place)) version->listeners[i].isStopped = true;
        }
    }
}

void Mods::TellWhatChanged(App& app) {
    Seen now;
    for (const Document& document : app.documents)
        if (!document.path.empty()) now.files.push_back(document.path);
    const Document* document = app.FileInFront();
    if (document) now.document = document->path;
    if (const CodeEditor* code = document ? dynamic_cast<const CodeEditor*>(document->editor.get()) : nullptr) now.cursor = code->Buffer().cursor, now.anchor = code->Buffer().anchor, now.revision = code->Buffer().Revision();
    const auto path = [](const std::string& text) { return FromAll(text.empty() ? None() : FromText(text)); };
    for (const std::string& saved : std::exchange(m_saved, {})) Tell(app, "save", path(saved), ModPlace::Nowhere);
    if (!m_seen) return void(m_seen = std::make_unique<Seen>(std::move(now)));
    const Seen before = std::exchange(*m_seen, now);
    if (now.files != before.files) {
        for (const std::string& file : now.files)
            if (!std::ranges::contains(before.files, file)) Tell(app, "open", path(file), ModPlace::Nowhere);
        for (const std::string& file : before.files)
            if (!std::ranges::contains(now.files, file)) Tell(app, "close", path(file), ModPlace::Nowhere);
    }
    if (now.document != before.document) Tell(app, "document", path(now.document), ModPlace::Nowhere);
    else if (now.cursor != before.cursor || now.anchor != before.anchor || now.revision != before.revision) Tell(app, "selection", path(now.document), ModPlace::Nowhere);
}

// ─── Frame ──────────────────────────────────────────────────────────────────

void Mods::Update(App& app) {
    if (ImGui::GetFrameCount() < kFirstFrame) return;
    std::optional<PythonTurn> turn;
    if (HasPython()) turn.emplace();
    Look(app);
    for (Mod& mod : all) {
        if (std::exchange(mod.hasToLoad, false)) {
            if (mod.enabled) {
                Load(app, mod);
                continue;
            }
            Unload(app, mod);
            mod.memory = PyRef();
            mod.state = ModState::Off, mod.isOldVersion = false;
            mod.error.clear(), mod.errorPath.clear(), mod.errorLine = 0;
            app.Log(LogLevel::Info, "Mods", mod.name + " turned off");
        } else if (mod.isStuck) {
            Unload(app, mod);
            mod.isStuck = false, mod.isOldVersion = false, mod.state = ModState::Failed;
        }
    }
    PlacePanels(app);
    if (TakeColorChange()) GiveColors();
    if (std::ranges::none_of(all, [](const Mod& mod) { return mod.version != nullptr; })) return m_seen.reset(), m_saved.clear();
    const PythonTurn first; // the one that just started has none yet
    TellWhatChanged(app);
}

void Mods::EndFrame(App& app) {
    for (Mod& mod : all) {
        if (!mod.version || mod.version->requests.empty()) continue;
        const PythonTurn turn;
        const std::shared_ptr<ModVersion> version = mod.version;
        std::vector<ModRequest> waiting;
        for (ModRequest& request : std::exchange(version->requests, {})) {
            std::optional<Json> answer;
            try {
                request.call.seconds = ImGui::GetTime() - request.since;
                answer = request.operation->run(app, request.call);
                ++request.call.frames;
                if (!answer && request.call.seconds > GetSettings().Number("remote.patience")) throw std::runtime_error("it took too long");
            } catch (const std::exception& problem) {
                EndRequest(app, request);
                app.Log(LogLevel::Warning, "Mods", std::format("{}: {} failed: {}", mod.name, request.operation->name, problem.what()), mod.code);
                continue;
            }
            if (!answer) {
                waiting.push_back(std::move(request));
                continue;
            }
            EndRequest(app, request);
            if (request.then && !mod.isStuck) Call(app, mod, request.then, FromAll(FromJson(*answer)), ModPlace::Nowhere);
        }
        std::ranges::move(version->requests, std::back_inserter(waiting)); // what the answers asked for
        version->requests = std::move(waiting);
    }
    if (HasPython()) {
        const PythonTurn turn;
        WriteThreadMessages(app);
    }
}

void Mods::BeginDraw(App& app) {
    if (std::ranges::none_of(all, [](const Mod& mod) { return mod.version != nullptr; })) return;
    const PythonTurn turn;
    const DrawingGuard guard;
    Tell(app, "frame", FromAll(), ModPlace::Frame);
}

void Mods::Draw(App& app) {
    if (std::ranges::none_of(all, [](const Mod& mod) { return mod.version != nullptr; })) return;
    const PythonTurn turn;
    for (Mod& mod : all) {
        if (!mod.version) continue;
        const std::shared_ptr<ModVersion> version = mod.version;
        const size_t count = version->panels.size();
        for (size_t i = 0; i < count; ++i)
            if (version->panels[i].isFloating && IsOpen(PanelsOf(mod)[i])) DrawFloating(app, mod, i);
    }
}

void Mods::DrawTab(App& app, std::string_view name) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kWideMargin), Px(metric::kMargin)));
    ImGui::BeginChild("##mod", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    bool isThere = false;
    for (Mod& mod : all) {
        const std::vector<ModPanelState> panels = PanelsOf(mod);
        const auto found = std::ranges::find(panels, name, &ModPanelState::name);
        if (found == panels.end()) continue;
        const PythonTurn turn;
        DrawPanel(app, mod, static_cast<size_t>(found - panels.begin()));
        isThere = true;
        break;
    }
    if (!isThere) Muted("Waiting for its mod"); // in the first moments after the start
    ImGui::EndChild();
}

void Mods::DrawFloating(App& app, Mod& mod, size_t index) {
    const ModPanelState panel = PanelsOf(mod)[index];
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float step = Px(kPanelStep) * static_cast<float>(index + static_cast<size_t>(&mod - all.data()));
    ImGui::SetNextWindowSize({Px(kPanelWidth), Px(kPanelHeight)}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos({viewport->GetCenter().x - Px(kPanelWidth) * 0.5f + step, viewport->GetCenter().y - Px(kPanelHeight) * 0.5f + step}, ImGuiCond_FirstUseEver);
    bool isOpen = true;
    if (ImGui::Begin(std::format("{}###{}", panel.title, panel.name).c_str(), &isOpen, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoFocusOnAppearing)) {
        DrawPanel(app, mod, index);
    }
    ImGui::End();
    if (!isOpen) ShowPanel(panel, false);
}

void Mods::DrawPanel(App& app, Mod& mod, size_t index) {
    const std::shared_ptr<ModVersion> version = mod.version;
    version->labels.clear();
    if (!version->panels[index].isStopped && !mod.isStuck) {
        const DrawingGuard guard;
        const PyRef function = version->panels[index].run;
        if (!Call(app, mod, function, FromAll(), ModPlace::Panel)) version->panels[index].isStopped = true;
    } else {
        Tinted(Labeled(icon::kCircleAlert, "This panel stopped").c_str(), color::kRed);
        ImGui::TextWrapped("%s", mod.error.c_str());
        ImGui::PushTextWrapPos(0);
        Muted("It draws again when the file is saved.");
        ImGui::PopTextWrapPos();
        if (TextButton(icon::kFileCode, "Open code")) app.OpenText(mod.errorPath.empty() ? mod.code : mod.errorPath, mod.errorLine);
    }
    NameRow("");
}

// ─── Commands and panels ────────────────────────────────────────────────────

std::vector<ModPanelState> Mods::PanelsOf(const Mod& mod) {
    std::vector<ModPanelState> panels;
    if (mod.version)
        for (const ModFunctionOf& panel : mod.version->panels) panels.push_back({panel.name, PanelName(mod, panel.name), panel.isFloating});
    return panels;
}

bool Mods::IsOpen(const ModPanelState& panel) const {
    const auto place = m_app->panelPlaces.find(panel.name);
    return place == m_app->panelPlaces.end() || !place->second.isClosed;
}

void Mods::ShowPanel(const ModPanelState& panel, bool isOpen) {
    if (!isOpen) m_app->RemovePanel(panel.name, true);
    else if (panel.isFloating) m_app->panelPlaces.erase(panel.name);
    else m_app->ShowPanel(panel.name);
}

bool Mods::ShowPanel(std::string_view name) {
    for (const Mod& mod : all)
        for (const ModPanelState& panel : PanelsOf(mod))
            if (panel.name == name) return ShowPanel(panel, true), true;
    return false;
}

void Mods::PlacePanels(App& app) {
    if (m_isFirstLook || app.groupsWidth <= 0) return; // until then the tabs of the session before wait
    std::vector<ModPanelState> tabs;
    for (const Mod& mod : all)
        for (const ModPanelState& panel : PanelsOf(mod))
            if (!panel.isFloating) tabs.push_back(panel);
    std::vector<std::string> left;
    for (const Document& document : app.documents)
        if (document.IsPanel() && !std::ranges::contains(tabs, document.Name(), &ModPanelState::name)) left.push_back(document.Name());
    for (const std::string& name : left) app.RemovePanel(name, false);
    for (const ModPanelState& panel : tabs)
        if (IsOpen(panel)) app.PlacePanel(panel.name);
}

bool Mods::IsShown(const ModPanelState& panel) const { return panel.isFloating ? IsOpen(panel) : m_app->IsFront(panel.name); }

std::vector<ModCommand> Mods::Commands() const {
    std::vector<ModCommand> commands;
    for (const Mod& mod : all) {
        if (!mod.version) continue;
        for (const ModFunctionOf& command : mod.version->commands) commands.push_back({command.name, command.title, mod.name, mod.path, false, command.isOnBoard});
        for (const ModPanelState& panel : PanelsOf(mod)) commands.push_back({mod.name + kPanelMark + panel.title, (IsShown(panel) ? "Hide " : "Show ") + panel.title, mod.name, mod.path, true});
    }
    return commands;
}

bool Mods::HasCommand(std::string_view id) const { return std::ranges::contains(Commands(), id, &ModCommand::id); }

bool Mods::RunCommand(App& app, std::string_view id) {
    for (Mod& mod : all) {
        if (!mod.version || mod.isStuck) continue;
        for (const ModPanelState& panel : PanelsOf(mod))
            if (id == mod.name + kPanelMark + panel.title) return ShowPanel(panel, !IsShown(panel)), true;
        const std::shared_ptr<ModVersion> version = mod.version;
        const auto found = std::ranges::find(version->commands, id, &ModFunctionOf::name);
        if (found == version->commands.end() || found->isStopped) continue;
        const PythonTurn turn;
        const size_t index = static_cast<size_t>(found - version->commands.begin());
        const PyRef function = found->run;
        if (!Call(app, mod, function, FromAll(), ModPlace::Nowhere)) version->commands[index].isStopped = true;
        return true;
    }
    return false;
}

} // namespace next
