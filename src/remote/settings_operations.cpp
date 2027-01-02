#include "app/app.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <stdexcept>

/// The settings of the user and of the open folder, the same ones that the screen of settings shows.
namespace next {
namespace {

Json ToJson(const SettingValue& value) {
    if (const double* number = std::get_if<double>(&value)) return ShortNumber(static_cast<float>(*number));
    return std::visit([](const auto& any) { return Json(any); }, value);
}

const char* NameOf(SettingLayer layer) { return layer == SettingLayer::Project ? "folder" : layer == SettingLayer::Editor ? "user" : "default"; }

std::vector<std::string> ShownOptions(const Setting& setting) {
    std::vector<std::string> shown = setting.options;
    std::erase_if(shown, [&](const std::string& option) { return IsHiddenOption(setting.id, option); });
    return shown;
}

Json Describe(const Setting& setting) {
    constexpr const char* kTypes[] = {"switch", "number", "choice", "keys", "text"};
    const Settings& settings = GetSettings();
    Json each = {{"id", setting.id}, {"title", setting.title}, {"detail", setting.detail}, {"type", kTypes[static_cast<int>(setting.type)]}, {"value", ToJson(settings.Value(setting.id))}, {"from", NameOf(settings.Origin(setting.id))}};
    if (each["from"] != "default") each["default"] = ToJson(setting.standard);
    if (setting.type == SettingType::Number) each["minimum"] = ShortNumber(static_cast<float>(setting.minimum)), each["maximum"] = ShortNumber(static_cast<float>(setting.maximum));
    if (!setting.unit.empty()) each["unit"] = setting.unit;
    if (setting.type == SettingType::Choice) each["options"] = ShownOptions(setting);
    return each;
}

std::optional<Json> ListSettings(App&, RemoteCall& call) {
    const std::string search = Plain(call.Get<std::string>("search", ""));
    Json sections = Json::object();
    for (const SettingSection& section : GetSettings().Sections())
        for (const Setting& setting : section.settings) {
            if (IsHiddenSetting(setting.id)) continue;
            if (!Plain(section.title + setting.id + setting.title + setting.detail).contains(search)) continue;
            sections[section.title].push_back(Describe(setting));
        }
    return sections;
}

/// The value in the terms of the setting. Throws with what it can be.
SettingValue Fit(const Setting& setting, const Json& value) {
    switch (setting.type) {
    case SettingType::Switch:
        if (value.is_boolean()) return value.get<bool>();
        throw std::runtime_error(setting.id + " is true or false");
    case SettingType::Number:
        if (value.is_number() && value.get<double>() >= setting.minimum && value.get<double>() <= setting.maximum) return value.get<double>();
        throw std::runtime_error(std::format("{} is a number from {:g} to {:g}", setting.id, setting.minimum, setting.maximum));
    case SettingType::Choice:
        if (value.is_string() && std::ranges::contains(ShownOptions(setting), value.get<std::string>())) return value.get<std::string>();
        throw std::runtime_error(setting.id + " can be " + Listed(ShownOptions(setting)));
    default:
        if (value.is_string()) return value.get<std::string>();
        throw std::runtime_error(setting.id + " is a text");
    }
}

const Setting& SettingNamed(const std::string& id) {
    const Setting* setting = GetSettings().Find(id);
    if (!setting) throw std::runtime_error("There is no setting " + id + ". The operation settings lists them");
    if (id.starts_with("agent.") || id.starts_with("remote.") || id.starts_with("assistant.")) throw std::runtime_error("Only the person changes " + id + ", because it says what agents may do");
    if (id.starts_with("storage.")) throw std::runtime_error("Only the person changes " + id + ", because it says where files are moved to");
    if (id.starts_with("team.")) throw std::runtime_error("Only the person changes " + id + ", because it says who reaches this computer");
    if (id.starts_with("phone.")) throw std::runtime_error("Only the person changes " + id + ", because it says who sees and answers the agents");
    if (id.starts_with("bots.")) throw std::runtime_error("Only the person changes " + id + ", because a bot writes to conversations by itself");
    if (id == "terminal.shell") throw std::runtime_error("Only the person chooses the program of the terminal");
    if (id == "code.cpp-server" || id == "code.python-server") throw std::runtime_error("Only the person chooses the program of a language server");
    return *setting;
}

std::optional<Json> ChangeSettings(App& app, RemoteCall& call) {
    Settings& settings = GetSettings();
    const std::string of = call.Get<std::string>("of", "user");
    if (of != "user" && of != "folder") throw std::runtime_error("of has to be user or folder");
    if (of == "folder" && !app.HasFolder()) throw std::runtime_error("No folder is open");
    struct Change {
        const Setting* setting;
        SettingLayer layer;
        std::optional<SettingValue> value;
    };
    std::vector<Change> changes;
    for (const auto& [id, value] : call.parameters["values"].items()) {
        const Setting& setting = SettingNamed(id);
        const SettingLayer layer = of == "folder" ? SettingLayer::Project : SettingLayer::Editor;
        if (layer == SettingLayer::Project && setting.userOnly) throw std::runtime_error(id + " counts only from the settings of the user");
        if (!settings.Problem(layer).empty()) throw std::runtime_error("The file of these settings cannot be read, so nothing is written over it: " + settings.Problem(layer));
        changes.push_back({&setting, layer, value.is_null() ? std::nullopt : std::optional(Fit(setting, value))});
    }
    for (const Change& change : changes) // after all of them are known to be right
        if (change.value) settings.Of(change.layer)[change.setting->id] = *change.value;
        else settings.Of(change.layer).erase(change.setting->id);
    Json now = Json::object();
    for (const Change& change : changes) now[change.setting->id] = ToJson(settings.ValueIn(SettingLayer::Project, *change.setting));
    return now;
}

} // namespace

std::vector<RemoteOperation> SettingOperations() {
    return {
        {"settings", "The settings of the editor, with the keys of the commands: value, where it comes from, limits and options.",
         R"({"search": {"type": "string", "description": "Part of the title, of the id or of the section, such as terminal or shortcut"}})", {}, RemoteEffect::Reads, ListSettings},
        {"set_settings", "Changes settings by their id, all of them or none when one is wrong. They count at once, and are written to the file by themselves. What the agents may do is changed only by the person.",
         R"({"values": {"type": "object", "description": "Such as {\"code.text-size\": 15}. null goes back to the value of below"},
             "of": {"type": "string", "enum": ["user", "folder"], "description": "For every folder of this computer, which is the usual, or only for the open one"}})",
         {"values"}, RemoteEffect::Changes, ChangeSettings},
    };
}

} // namespace next
