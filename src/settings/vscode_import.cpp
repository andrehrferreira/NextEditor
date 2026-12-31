#include "settings/vscode_import.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/places.h"
#include "settings/settings.h"
#include "ui/theme.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <json.hpp>
#include <optional>
#include <ranges>
#include <set>

namespace next {
namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

/// VS Code makes everything 20 percent larger for each step of zoom.
constexpr double kZoomStep = 1.2;
/// Line of VS Code on Windows when its setting is 0, compared with the text.
constexpr double kGoldenLine = 1.35;
/// Below it a line height of VS Code is a multiple of the text, and from it on pixels.
constexpr double kLeastLinePixels = 8;
/// What VS Code shows when its settings name no theme: the default of now, then the one of the versions before it.
constexpr const char* kDefaultThemes[] = {"Dark 2026", "Dark Modern"};
constexpr const char* kThemeMod = "vscode_theme.py";
constexpr int kDeepestInclude = 8;

/// Colours of this editor, each with the keys of a theme of VS Code that give it. The first key that the theme has wins.
struct ColorSource {
    const char* name;
    const char* keys[3];
};
constexpr ColorSource kColors[] = {
    {"background", {"editor.background"}},
    {"title", {"titleBar.activeBackground"}},
    {"panel", {"sideBar.background", "panel.background", "editor.background"}},
    {"strip", {"editorGroupHeader.tabsBackground", "tab.inactiveBackground"}},
    {"edge", {"sideBar.border", "panel.border", "editorGroup.border"}},
    {"surface", {"editorWidget.background", "dropdown.background"}},
    {"field", {"input.background"}},
    {"line", {"editorWidget.border", "widget.border", "panel.border"}},
    {"selection", {"list.inactiveSelectionBackground", "list.activeSelectionBackground"}},
    {"hover", {"list.hoverBackground"}},
    {"text", {"foreground", "editor.foreground"}},
    {"muted", {"descriptionForeground"}},
    {"accent", {"activityBar.foreground", "foreground"}},
    {"blue", {"textLink.foreground"}},
    {"gold", {"list.warningForeground", "editorWarning.foreground"}},
    {"red", {"errorForeground", "list.errorForeground"}},
    {"green", {"gitDecoration.addedResourceForeground"}},
};

/// Settings of VS Code that this file reads, apart from those that have no equivalent.
const std::set<std::string, std::less<>> kRead = {
    "window.zoomLevel",           "editor.fontSize",           "editor.lineHeight",
    "editor.tabSize",             "editor.minimap.enabled",    "editor.quickSuggestions",
    "terminal.integrated.fontSize", "terminal.integrated.scrollback", "terminal.integrated.defaultProfile.windows",
    "terminal.integrated.profiles.windows", "workbench.hover.delay", "workbench.colorTheme",
};

struct Outcome {
    std::vector<std::string> copied;
    std::vector<std::string> missing;
};

fs::path Environment(const char* name) { return PathFrom(Variable(name)); }

/// Discarded when the file is missing or is not JSON.
Json ReadJson(const fs::path& file) { return Json::parse(WithoutComments(ReadFile(file)), nullptr, false); }

std::string TextOf(const SettingValue& value) {
    if (const bool* isOn = std::get_if<bool>(&value)) return *isOn ? "on" : "off";
    if (const double* number = std::get_if<double>(&value)) return std::format("{:g}", *number);
    return std::get<std::string>(value);
}

// ─── Settings ───────────────────────────────────────────────────────────────

/// Gives a setting of the user the value of VS Code. One equal to the default leaves the file of the user without it.
void Give(std::string_view id, SettingValue value, Outcome& outcome) {
    Settings& settings = GetSettings();
    const Setting& setting = *settings.Find(id);
    if (double* number = std::get_if<double>(&value)) *number = std::clamp(*number, setting.minimum, setting.maximum);
    SettingValues& user = settings.Of(SettingLayer::Editor);
    if (value == setting.standard) user.erase(setting.id);
    else user[setting.id] = value;
    outcome.copied.push_back(std::format("{} = {}", id, TextOf(value)));
}

/// Words come while typing unless VS Code turned them off for the code.
bool Suggests(const Json& code) {
    const auto found = code.find("editor.quickSuggestions");
    if (found == code.end()) return true;
    if (found->is_boolean()) return found->get<bool>();
    if (!found->is_object() || !found->contains("other")) return true;
    const Json& other = (*found)["other"];
    return other.is_boolean() ? other.get<bool>() : other != "off";
}

/// The program of the terminal here for the profile of VS Code, from its name or from the program that it runs.
std::optional<std::string> ShellOf(const Json& code) {
    const auto profile = code.find("terminal.integrated.defaultProfile.windows");
    if (profile == code.end() || !profile->is_string()) return std::nullopt;
    std::string described = profile->get<std::string>();
    if (const auto profiles = code.find("terminal.integrated.profiles.windows"); profiles != code.end() && profiles->is_object())
        if (const auto own = profiles->find(described); own != profiles->end() && own->is_object() && own->contains("path"))
            described += " " + ((*own)["path"].is_array() ? (*own)["path"].dump() : (*own)["path"].dump());
    std::ranges::transform(described, described.begin(), [](char letter) { return static_cast<char>(std::tolower(static_cast<unsigned char>(letter))); });
    if (described.contains("wsl")) return "WSL";
    if (described.contains("git bash") || described.contains("git\\\\bin\\\\bash")) return "Git Bash";
    if (described.contains("powershell") || described.contains("pwsh")) return "PowerShell";
    if (described.contains("command prompt") || described.contains("cmd.exe")) return "Command Prompt";
    return std::nullopt;
}

using Values = std::vector<std::pair<const char*, SettingValue>>;

/// The values here for those of VS Code. With `isWhole`, what VS Code shows when a setting is not in its file counts too, so that
/// both editors end the same.
Values Translate(const Json& code, bool isWhole) {
    Values values;
    const auto has = [&](const char* key) { return isWhole || code.contains(key); };
    const auto number = [&](const char* key, double standard) {
        const auto found = code.find(key);
        return found != code.end() && found->is_number() ? found->get<double>() : standard;
    };
    const auto map = code.find("editor.minimap.enabled");
    if (has("window.zoomLevel")) values.emplace_back("appearance.scale", std::round(100 * std::pow(kZoomStep, number("window.zoomLevel", 0)) / 5) * 5);
    const double size = std::max(std::round(number("editor.fontSize", 14)), 1.0);
    if (has("editor.fontSize")) values.emplace_back("code.text-size", size);
    const double asked = number("editor.lineHeight", 0);
    const double line = std::round(asked <= 0 ? size * kGoldenLine : asked < kLeastLinePixels ? asked * size : asked);
    // A line here is the whole pixels below the text times the percent, so the percent is the least that reaches the line.
    if (has("editor.lineHeight")) values.emplace_back("code.line-height", std::ceil(line * 100 / size));
    if (has("editor.tabSize")) values.emplace_back("code.indent", std::round(number("editor.tabSize", 4)));
    if (has("editor.minimap.enabled")) values.emplace_back("code.minimap", map == code.end() || !map->is_boolean() || map->get<bool>());
    if (has("editor.quickSuggestions")) values.emplace_back("code.suggestions", Suggests(code));
    if (has("terminal.integrated.fontSize")) values.emplace_back("terminal.text-size", std::round(number("terminal.integrated.fontSize", 14)));
    if (has("terminal.integrated.scrollback")) values.emplace_back("terminal.kept-lines", std::round(number("terminal.integrated.scrollback", 1000)));
    if (code.contains("workbench.hover.delay")) values.emplace_back("appearance.tooltip-delay", number("workbench.hover.delay", 500));
    if (const std::optional<std::string> shell = ShellOf(code)) values.emplace_back("terminal.shell", *shell);
    return values;
}

void ImportSettings(const Json& code, Outcome& outcome) {
    for (auto& [id, value] : Translate(code, true)) Give(id, std::move(value), outcome);
    if (code.contains("terminal.integrated.defaultProfile.windows") && !ShellOf(code)) outcome.missing.push_back("terminal.integrated.defaultProfile.windows");
    for (const auto& [key, value] : code.items())
        if (!kRead.contains(key)) outcome.missing.push_back(key);
}

// ─── Theme ──────────────────────────────────────────────────────────────────

/// Folders of the extensions of VS Code: those of the user, then those that come with it.
std::vector<fs::path> ExtensionFolders() {
    std::vector<fs::path> folders, installs;
    if (const fs::path home = HomeFolder(); !home.empty()) folders.push_back(home / ".vscode/extensions");
    if (const fs::path local = Environment("LOCALAPPDATA"); !local.empty()) installs.push_back(local / "Programs/Microsoft VS Code");
    if (const fs::path programs = Environment("ProgramFiles"); !programs.empty()) installs.push_back(programs / "Microsoft VS Code");
    // Where the package and the snap of Linux put it.
    if (!*kProgramEnding) installs.insert(installs.end(), {"/usr/share/code", "/snap/code/current", "/snap/code/current/usr/share/code"});
    // The command code is in the folder bin of the installation, wherever that is. On Linux it is often a link to there.
    std::error_code problem;
    const std::string path = Variable("PATH");
    for (const auto part : std::views::split(path, *kProgramEnding ? ';' : ':')) {
        const fs::path bin = PathFrom(std::string(part.begin(), part.end()));
        if (bin.empty()) continue;
        if (*kProgramEnding) {
            if (fs::exists(bin / "code.cmd", problem)) installs.push_back(bin.parent_path());
        } else if (const fs::path command = fs::canonical(bin / "code", problem); !problem) {
            installs.push_back(command.parent_path().parent_path());
        }
    }
    for (const fs::path& install : installs) {
        if (fs::is_directory(install / "resources/app/extensions", problem)) folders.push_back(install / "resources/app/extensions");
        // Newer versions keep it in a folder named by the version.
        for (const fs::directory_entry& version : fs::directory_iterator(install, fs::directory_options::skip_permission_denied, problem))
            if (fs::is_directory(version.path() / "resources/app/extensions", problem)) folders.push_back(version.path() / "resources/app/extensions");
    }
    return folders;
}

/// The file of the theme that VS Code names so in its settings: the id that an extension gives it, or its title.
std::optional<fs::path> FindTheme(const std::string& name) {
    std::error_code problem;
    for (const fs::path& folder : ExtensionFolders())
        for (const fs::directory_entry& extension : fs::directory_iterator(folder, fs::directory_options::skip_permission_denied, problem)) {
            const Json package = ReadJson(extension.path() / "package.json");
            if (!package.is_object() || !package.contains("contributes") || !package["contributes"].is_object()) continue;
            const Json& themes = package["contributes"].value("themes", Json::array());
            const Json words = ReadJson(extension.path() / "package.nls.json");
            for (const Json& theme : themes) {
                if (!theme.is_object() || !theme.contains("path") || !theme["path"].is_string()) continue;
                std::string title = theme.contains("label") && theme["label"].is_string() ? theme["label"].get<std::string>() : "";
                if (title.size() > 2 && title.front() == '%' && title.back() == '%' && words.is_object()) {
                    const auto word = words.find(title.substr(1, title.size() - 2));
                    if (word != words.end() && word->is_string()) title = word->get<std::string>();
                }
                const bool isNamed = theme.contains("id") && theme["id"].is_string() ? theme["id"] == name : false;
                if (isNamed || title == name) return extension.path() / PathFrom(theme["path"].get<std::string>());
            }
        }
    return std::nullopt;
}

/// The colours of a theme over those of the theme that it includes.
Json ColorsOf(const fs::path& file, int depth = 0) {
    const Json theme = ReadJson(file);
    if (!theme.is_object()) return Json::object();
    Json colors = depth < kDeepestInclude && theme.contains("include") && theme["include"].is_string() ? ColorsOf(file.parent_path() / PathFrom(theme["include"].get<std::string>()), depth + 1) : Json::object();
    if (theme.contains("colors") && theme["colors"].is_object()) colors.update(theme["colors"]);
    return colors;
}

/// "#rgb", "#rgba", "#rrggbb" or "#rrggbbaa" of VS Code.
std::optional<ImU32> ColorFrom(const Json& value) {
    if (!value.is_string()) return std::nullopt;
    std::string hex = value.get<std::string>();
    if (!hex.starts_with('#')) return std::nullopt;
    hex.erase(0, 1);
    if (hex.size() == 3 || hex.size() == 4) hex = std::views::join(hex | std::views::transform([](char digit) { return std::string(2, digit); })) | std::ranges::to<std::string>();
    if (hex.size() == 6) hex += "ff";
    if (hex.size() != 8 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return std::nullopt;
    const unsigned long rgba = std::stoul(hex, nullptr, 16);
    return IM_COL32((rgba >> 24) & 0xFF, (rgba >> 16) & 0xFF, (rgba >> 8) & 0xFF, rgba & 0xFF);
}

/// A colour that lets what is below show through, as it looks over `below`. A mod gives the blocks whole colours.
ImU32 Over(ImU32 top, ImU32 below) {
    const unsigned alpha = (top >> IM_COL32_A_SHIFT) & 0xFF;
    const auto mix = [&](int shift) { return (((top >> shift) & 0xFF) * alpha + ((below >> shift) & 0xFF) * (255 - alpha) + 127) / 255; };
    return IM_COL32(mix(IM_COL32_R_SHIFT), mix(IM_COL32_G_SHIFT), mix(IM_COL32_B_SHIFT), 255);
}

/// Python of the mod that gives the colours to the editor.
std::string ThemeMod(std::string theme, const std::vector<std::pair<std::string, ImU32>>& colors) {
    std::erase_if(theme, [](char letter) { return letter == '"' || letter == '\\'; });
    std::string text = std::format(R"("""The colors of the theme {} of VS Code, written by Import Settings from VS Code. Turn it off in Plugins
to have the colors of the editor again. The import writes it again, so a change here lasts until the next one."""
import editor

for name, color in {{
)",
                                   theme);
    for (const auto& [name, color] : colors)
        text += std::format("    \"{}\": \"#{:02x}{:02x}{:02x}\",\n", name, (color >> IM_COL32_R_SHIFT) & 0xFF, (color >> IM_COL32_G_SHIFT) & 0xFF, (color >> IM_COL32_B_SHIFT) & 0xFF);
    return text + "}.items():\n    editor.theme[name] = color\n";
}

/// Writes the mod of the theme. Returns the name of the theme, empty when it was not found.
std::string ImportTheme(App& app, const Json& code, Outcome& outcome) {
    const auto named = code.find("workbench.colorTheme");
    std::vector<std::string> names(std::begin(kDefaultThemes), std::end(kDefaultThemes));
    if (named != code.end() && named->is_string()) names = {named->get<std::string>()};
    for (const std::string& name : names) {
        const std::optional<fs::path> file = FindTheme(name);
        if (!file) continue;
        const Json found = ColorsOf(*file);
        std::vector<std::pair<std::string, ImU32>> colors;
        const ImU32 below = ColorFrom(found.value("sideBar.background", "")).value_or(ColorFrom(found.value("editor.background", "")).value_or(color::kPanel));
        for (const ColorSource& source : kColors)
            for (const char* key : source.keys)
                if (const std::optional<ImU32> color = key && found.contains(key) ? ColorFrom(found[key]) : std::nullopt) {
                    colors.emplace_back(source.name, Over(*color, below));
                    break;
                }
        if (colors.empty()) break; // a theme of TextMate, without the colours of the window
        const fs::path mod = GetSettings().Path(SettingLayer::Editor).parent_path() / "mods" / kThemeMod;
        if (const std::string problem = WriteWhole(mod, ThemeMod(name, colors)); !problem.empty()) {
            app.Log(LogLevel::Error, "Settings", PathText(mod) + " could not be written: " + problem);
            break;
        }
        outcome.copied.push_back(std::format("workbench.colorTheme = {} ({} colors, in the mod {})", name, colors.size(), kThemeMod));
        return name;
    }
    outcome.missing.push_back(std::format("workbench.colorTheme ({} was not found among the themes of VS Code)", names.front()));
    return "";
}

} // namespace

std::string WithoutComments(std::string_view text) {
    std::string plain;
    plain.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '"') {
            const size_t start = i;
            for (++i; i < text.size() && text[i] != '"'; ++i)
                if (text[i] == '\\') ++i;
            plain.append(text.substr(start, i - start + 1));
        } else if (text.substr(i, 2) == "//") {
            const size_t end = text.find('\n', i);
            if (end == std::string_view::npos) break;
            i = end - 1;
        } else if (text.substr(i, 2) == "/*") {
            const size_t end = text.find("*/", i + 2);
            if (end == std::string_view::npos) break;
            i = end + 1;
        } else {
            if (text[i] == '}' || text[i] == ']')
                if (const size_t last = plain.find_last_not_of(" \t\r\n"); last != std::string::npos && plain[last] == ',') plain.erase(last, 1);
            plain += text[i];
        }
    }
    return plain;
}

std::string SettingsFromVsCode(std::string_view settings) {
    const Json code = Json::parse(settings, nullptr, false);
    Json own = Json::object();
    if (code.is_object())
        for (const auto& [id, value] : Translate(code, false)) own[id] = std::visit([](const auto& any) { return Json(any); }, value);
    return own.dump();
}

void ImportFromVsCode(App& app) {
    const fs::path file = SettingsFolder() / "Code/User/settings.json";
    const Json code = ReadJson(file);
    if (!code.is_object()) return app.Notify(LogLevel::Error, "Settings", "The settings of VS Code cannot be read at " + PathText(file));
    if (const std::string& problem = GetSettings().Problem(SettingLayer::Editor); !problem.empty())
        return app.Notify(LogLevel::Error, "Settings", "Your settings file cannot be read, so nothing is written over it: " + problem);
    Outcome outcome;
    ImportSettings(code, outcome);
    const std::string theme = ImportTheme(app, code, outcome);
    for (const std::string& line : outcome.copied) app.Log(LogLevel::Info, "Settings", "From VS Code: " + line);
    for (const std::string& line : outcome.missing) app.Log(LogLevel::Info, "Settings", "From VS Code, no equivalent here: " + line);
    app.Notify(LogLevel::Info, "Settings",
               std::format("{} settings came from VS Code{}. {} have no equivalent here, and the output names them", outcome.copied.size() - (theme.empty() ? 0 : 1),
                           theme.empty() ? "" : ", with the theme " + theme, outcome.missing.size()));
}

} // namespace next
