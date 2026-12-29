#include "app/app.h"
#include "app/commands.h"
#include "code/editor_code.h"
#include "mods/mod_module.h"
#include "mods/mod_version.h"
#include "mods/mods.h"
#include "mods/python_api.h"
#include "platform/files.h"
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>

/// What the module editor asks for, apart from drawing.
namespace next {
namespace {

constexpr std::array kEvents = {"frame", "open", "close", "save", "document", "selection", "unload"};

/// Printed by a thread of a mod, which cannot reach the log. The interpreter is one at a time, so nothing else guards it.
struct ThreadMessage {
    LogLevel level;
    std::string text;
};
std::vector<ThreadMessage> g_messages;

PyRef Function(const ModArguments& given, size_t index) {
    if (!PyCallable_Check(given[index])) throw std::runtime_error("This has to be a function. Write its name without ()");
    return PyRef::Share(given[index]);
}

/// The same name again takes the place of the one before.
void Put(std::vector<ModFunctionOf>& list, ModFunctionOf added) {
    const auto same = std::ranges::find(list, added.name, &ModFunctionOf::name);
    if (same == list.end()) list.push_back(std::move(added));
    else *same = std::move(added);
}

PyRef AddCommand(const ModArguments& given) {
    ModContext& now = RunningMod();
    const std::string id = given.Text(0);
    const auto isOf = [&](const Mod& mod) { return &mod != &now.mod && mod.version && std::ranges::contains(mod.version->commands, id, &ModFunctionOf::name); };
    const auto isOfPlugin = [&](const Plugin& plugin) { return std::ranges::contains(plugin.commands, id, &PluginCommand::id); };
    if (id.empty() || FindCommand(id) || std::ranges::any_of(now.app.mods.all, isOf) || std::ranges::any_of(now.app.plugins.all, isOfPlugin)) throw std::runtime_error("The id of the command is taken: " + id);
    Put(now.version.commands, {id, given.Text(1), Function(given, 2), false, false, given.Bool(3)});
    return None();
}

PyRef AddPanel(const ModArguments& given) {
    ModContext& now = RunningMod();
    const std::string title = given.Text(0);
    if (title.empty()) throw std::runtime_error("The panel needs a title");
    Put(now.version.panels, {title, title, Function(given, 1), false, given.Bool(2)});
    return None();
}

PyRef Listen(const ModArguments& given) {
    const std::string event = given.Text(0);
    if (!std::ranges::contains(kEvents, event)) throw std::runtime_error("There is no event " + event + ". There are " + Listed({kEvents.begin(), kEvents.end()}));
    RunningMod().version.listeners.push_back({event, event, Function(given, 1)});
    return None();
}

/// An operation of the editor. One that takes several frames goes on in Mods::EndFrame.
PyRef CallOperation(const ModArguments& given) {
    ModContext& now = RunningMod();
    const std::string name = given.Text(0);
    const auto operation = std::ranges::find(RemoteOperations(), name, &RemoteOperation::name);
    if (operation == RemoteOperations().end() || operation->isInternal) throw std::runtime_error("There is no operation " + name);
    ModRequest request;
    request.operation = &*operation;
    request.call.client = now.mod.name;
    request.call.parameters = ToJson(given[1]);
    request.since = ImGui::GetTime();
    CheckParameters(*operation, request.call.parameters);
    if (!IsNone(given[2])) {
        request.then = Function(given, 2);
        now.version.requests.push_back(std::move(request));
        return None();
    }
    const auto end = [&] {
        if (request.call.cleanup) request.call.cleanup(now.app);
    };
    std::optional<Json> answer;
    try {
        answer = operation->run(now.app, request.call);
    } catch (...) {
        end();
        throw;
    }
    ++request.call.frames;
    if (!answer && operation->effect != RemoteEffect::Reads) return now.version.requests.push_back(std::move(request)), None();
    end();
    if (!answer) throw std::runtime_error(name + " takes several frames. Pass then=, a function that gets the answer");
    return FromJson(*answer);
}

PyRef WriteMessage(const ModArguments& given) {
    const LogLevel level = given.Text(0) == "warning" ? LogLevel::Warning : LogLevel::Info;
    if (!IsThreadOfWindow()) return g_messages.push_back({level, given.Text(1)}), None();
    const ModContext& now = RunningMod();
    now.app.Log(level, now.mod.name, given.Text(1));
    return None();
}

PyRef Memory(const ModArguments&) { return RunningMod().version.memory; }

PyRef Folder(const ModArguments&) { return FromText(PathText(RunningMod().app.folder)); }

PyRef Agents(const ModArguments&) {
    App& app = RunningMod().app;
    return FromJson(app.mods.agents.Look(app));
}

PyRef AgentsRevision(const ModArguments&) {
    App& app = RunningMod().app;
    app.mods.agents.Look(app);
    return FromInteger(app.mods.agents.Revision());
}

// ─── Theme ──────────────────────────────────────────────────────────────────

const ThemeColor& ColorNamed(const std::string& name) {
    const auto found = std::ranges::find_if(ThemeColors(), [&](const ThemeColor& color) { return name == color.name; });
    if (found != ThemeColors().end()) return *found;
    std::vector<std::string> names;
    for (const ThemeColor& color : ThemeColors()) names.push_back(color.name);
    throw std::runtime_error("The theme has no color " + name + ". It has " + Listed(names));
}

PyRef ColorNames(const ModArguments&) {
    std::vector<PyRef> names;
    for (const ThemeColor& color : ThemeColors()) names.push_back(FromText(color.name));
    return TupleOf(std::move(names));
}

PyRef GetColor(const ModArguments& given) {
    const std::string name = given.Text(0);
    const auto& changed = RunningMod().version.colors;
    const auto own = changed.find(name);
    const ImU32 color = own == changed.end() ? *ColorNamed(name).value : own->second;
    const auto part = [&](int shift) { return static_cast<int>((color >> shift) & 0xFF); };
    const std::string text = std::format("#{:02x}{:02x}{:02x}", part(IM_COL32_R_SHIFT), part(IM_COL32_G_SHIFT), part(IM_COL32_B_SHIFT));
    return FromText(part(IM_COL32_A_SHIFT) == 255 ? text : text + std::format("{:02x}", part(IM_COL32_A_SHIFT)));
}

PyRef SetColor(const ModArguments& given) {
    const std::string name = ColorNamed(given.Text(0)).name;
    auto& changed = RunningMod().version.colors;
    if (IsNone(given[1])) changed.erase(name);
    else changed[name] = ToColor(given[1]);
    NoteColorChange();
    return None();
}

// ─── Documents ──────────────────────────────────────────────────────────────

/// The text of a tab. The one in front may not have its editor yet.
CodeEditor& CodeOf(App& app, const std::string& path) {
    const auto found = std::ranges::find(app.documents, path, &Document::path);
    if (path.empty() || found == app.documents.end()) throw std::runtime_error(path + " is not open in a tab");
    if (&*found == app.ActiveDocument()) app.ActiveEditor();
    CodeEditor* code = dynamic_cast<CodeEditor*>(found->editor.get());
    if (!code) throw std::runtime_error(path + " was not on the screen since the editor opened. The operation code reads it");
    if (!code->CanSave()) throw std::runtime_error(path + " is not a file of text");
    return *code;
}

/// Path of the file of text in front, or None. A panel of a mod does not count, so that its buttons work with the file.
PyRef FrontDocument(const ModArguments&) {
    App& app = RunningMod().app;
    app.ActiveEditor(); // a tab that was not drawn yet has none
    const Document* document = app.FileInFront();
    const CodeEditor* code = document ? dynamic_cast<const CodeEditor*>(document->editor.get()) : nullptr;
    return code && code->CanSave() ? FromText(code->Path()) : None();
}

bool IsStart(char letter) { return (static_cast<unsigned char>(letter) & 0xC0) != 0x80; }

/// Line and column from 1, where a column is a letter and not a byte.
PyRef FromPlace(const TextBuffer& buffer, Position place) {
    const std::string_view before = std::string_view(buffer.Lines()[static_cast<size_t>(place.line)]).substr(0, static_cast<size_t>(place.column));
    return FromAll(FromInteger(place.line + 1), FromInteger(std::ranges::count_if(before, IsStart) + 1));
}

Position ToPlace(const TextBuffer& buffer, PyObject* object) {
    const std::vector<PyRef> parts = ToItems(object);
    if (parts.size() != 2) throw std::runtime_error("A place is a line and a column, such as (12, 1)");
    const Position line = buffer.Clamp({static_cast<int>(std::clamp(ToNumber(parts[0].Get()), 1.0, 1e9)) - 1, 0});
    const std::string& text = buffer.Lines()[static_cast<size_t>(line.line)];
    size_t at = 0;
    for (double left = ToNumber(parts[1].Get()); left > 1 && at < text.size(); --left)
        do ++at;
        while (at < text.size() && !IsStart(text[at]));
    return {line.line, static_cast<int>(at)};
}

PyRef ReadDocument(const ModArguments& given) {
    CodeEditor& code = CodeOf(RunningMod().app, given.Text(0));
    const TextBuffer& buffer = code.Buffer();
    const std::string what = given.Text(1);
    if (what == "text") return FromText(buffer.Text());
    if (what == "selection") return FromText(buffer.SelectedText());
    if (what == "cursor") return FromPlace(buffer, buffer.cursor);
    if (what == "anchor") return FromPlace(buffer, buffer.anchor);
    if (what == "revision") return FromInteger(buffer.Revision());
    if (what == "language") return FromText(code.Speech().name);
    throw std::runtime_error("A document has no " + what);
}

PyRef ChangeDocument(const ModArguments& given) {
    const ModContext& now = RunningMod();
    TextBuffer& buffer = CodeOf(now.app, given.Text(0)).Buffer();
    const std::string what = given.Text(1);
    if (what == "selection") {
        std::string text = given.Text(2);
        std::erase(text, '\r');
        buffer.Replace(buffer.SelectionStart(), buffer.SelectionEnd(), text, "Change by " + now.mod.name);
    } else if (what == "cursor") {
        buffer.MoveTo(ToPlace(buffer, given[2]), false);
    } else if (what == "anchor") {
        const Position cursor = buffer.cursor;
        buffer.MoveTo(ToPlace(buffer, given[2]), false);
        buffer.MoveTo(cursor, true);
    }
    return None();
}

PyRef Interrupted(const ModArguments&) { return InterruptHarder(), None(); }

} // namespace

void WriteThreadMessages(App& app) {
    for (const ThreadMessage& message : std::exchange(g_messages, {})) app.Log(message.level, "Mods", message.text);
}

std::vector<ModFunction> ModEditorFunctions() {
    return {
        {"command", AddCommand}, {"panel", AddPanel},       {"on", Listen},           {"call", CallOperation},          {"log", WriteMessage},
        {"memory", Memory},      {"folder", Folder},        {"colors", ColorNames},   {"color", GetColor},              {"set_color", SetColor},
        {"front", FrontDocument}, {"read", ReadDocument},   {"change", ChangeDocument}, {"interrupted", Interrupted},
        {"agents", Agents},      {"agents_revision", AgentsRevision},
    };
}

} // namespace next
