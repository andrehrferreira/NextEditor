#include "settings/editor_settings.h"
#include "app/app.h"
#include "app/commands.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/key_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <imgui_internal.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

constexpr float kControlWidth = 220;
constexpr float kResetWidth = metric::kAction + metric::kMargin;
constexpr float kWidestList = 900;
constexpr float kSections = 200;

std::string TextOf(const Setting& setting, const SettingValue& value) {
    if (const bool* isOn = std::get_if<bool>(&value)) return *isOn ? "on" : "off";
    if (const double* number = std::get_if<double>(&value)) return std::format("{:.10g} {}", *number, setting.unit);
    const std::string& text = std::get<std::string>(value);
    return text.empty() ? "none" : text;
}

/// Other shortcuts with the same keys.
std::string SameKeys(const Setting& setting, const std::string& keys) {
    std::string names;
    for (const SettingSection& section : GetSettings().Sections())
        for (const Setting& other : section.settings)
            if (other.type == SettingType::Keys && other.id != setting.id && !keys.empty() && GetSettings().Text(other.id) == keys) names += (names.empty() ? "" : ", ") + other.title;
    return names;
}

} // namespace

SettingsEditor::SettingsEditor(App&) : m_reloads(GetSettings().Reloads()) { m_history.emplace(GetSettings().layers); }

void SettingsEditor::BeginFrame(App&, float) {
    // The steps hold whole copies, so after another program changed a file they would undo that change too.
    if (m_reloads != GetSettings().Reloads()) m_history.emplace(GetSettings().layers), m_reloads = GetSettings().Reloads();
}

std::string SettingsEditor::State() const {
    return std::format("\"layer\":\"{}\",\"shown\":{},\"recording\":{}", m_layer == SettingLayer::Project ? "folder" : "user", m_shown, Quoted(m_recording));
}

void SettingsEditor::Draw(App& app) {
    const std::vector<SettingSection>& sections = GetSettings().Sections();
    if (!app.settingSection.empty()) {
        const auto wanted = std::ranges::find(sections, app.settingSection, &SettingSection::title);
        if (wanted != sections.end()) m_section = static_cast<size_t>(wanted - sections.begin());
        m_onlyChanged = false;
        m_filter.clear();
        app.settingSection.clear();
    }
    app.isRecordingKeys = !m_recording.empty();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kWideMargin)));
    ImGui::BeginChild("Settings", {}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    DrawHeader(app);
    ImGui::BeginChild("Sections", {Px(kSections), 0});
    DrawSections();
    ImGui::EndChild();
    ImGui::SameLine(0, Px(metric::kDialogMargin));
    ImGui::BeginChild("List");
    DrawList(app);
    ImGui::EndChild();
    ImGui::EndChild();
}

bool SettingsEditor::IsShown(const Setting& setting) const {
    if (setting.isHidden) return false;
    if (setting.userOnly && m_layer == SettingLayer::Project) return false;
    if (IsHiddenSetting(setting.id)) return false;
    if (m_onlyChanged && !IsChanged(setting)) return false;
    return Matches(setting.title, m_filter) || Matches(setting.detail, m_filter) || Matches(setting.id, m_filter);
}

void SettingsEditor::Change(const Setting& setting, SettingValue value) {
    if (IsChanged(setting) && GetSettings().Of(m_layer).at(setting.id) == value) return;
    m_history->Edit("Change " + setting.title, [&](SettingLayers&) { GetSettings().Of(m_layer)[setting.id] = std::move(value); });
}

void SettingsEditor::Reset(const Setting& setting) {
    m_history->Edit("Reset " + setting.title, [&](SettingLayers&) { GetSettings().Of(m_layer).erase(setting.id); });
}

// ─── Parts ─────────────────────────────────────────────────────────────────

void SettingsEditor::DrawSections() {
    const std::vector<SettingSection>& sections = GetSettings().Sections();
    for (size_t i = 0; i < sections.size(); ++i) {
        if (std::ranges::all_of(sections[i].settings, &Setting::isHidden)) continue;
        const auto changed = std::ranges::count_if(sections[i].settings, [&](const Setting& setting) { return IsChanged(setting); });
        if (ImGui::Selectable(sections[i].title.c_str(), i == m_section && m_filter.empty() && !m_onlyChanged)) m_section = i, m_filter.clear(), m_onlyChanged = false;
        if (changed == 0) continue;
        const std::string count = std::to_string(changed);
        ImGui::SameLine();
        AlignRight(ImGui::CalcTextSize(count.c_str()).x + Px(metric::kGap));
        Tinted(count.c_str(), color::kBlue);
    }
}

void SettingsEditor::DrawHeader(App& app) {
    SearchField("filter", "Search settings", m_filter, std::min(ImGui::GetContentRegionAvail().x, Px(kSections + metric::kDialogMargin + kWidestList)));
    ImGui::Spacing();
    if (app.HasFolder()) m_layer = TabRow("layers", m_layer == SettingLayer::Project ? 1 : 0, {"User", "Folder"}) == 1 ? SettingLayer::Project : SettingLayer::Editor;
    else ImGui::AlignTextToFramePadding(), ImGui::TextUnformatted("User");
    ImGui::SameLine(0, Px(24));
    Checkbox("Only what was changed", &m_onlyChanged);
    ImGui::SameLine();
    const std::filesystem::path& path = GetSettings().Path(m_layer);
    std::error_code missing;
    if (IconButton("folder", icon::kFolderOpen, "Open the folder of this file", false, std::filesystem::is_directory(path.parent_path(), missing))) app.host.OpenFolder(path.parent_path());
    if (m_layer == SettingLayer::Editor) {
        ImGui::SameLine(0, Px(metric::kGap));
        if (IconButton("vscode", icon::kDownload, "Import Settings from VS Code", false, !path.empty())) RunCommand(app, "tools.import-vscode");
    }
    Muted(m_layer == SettingLayer::Project ? ("Only for " + app.ProjectName() + ", and the same for everyone who works on it. Wins over the user.").c_str() : "For every folder on this computer. A folder can change them.");
    if (const std::string& problem = GetSettings().Problem(m_layer); !problem.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kRed);
        ImGui::TextWrapped("%s  %s cannot be read, so nothing can be changed here until it is corrected: %s", icon::kCircleAlert, path.filename().string().c_str(), problem.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::Spacing();
}

void SettingsEditor::DrawList(App& app) {
    ImGui::BeginDisabled(!GetSettings().Problem(m_layer).empty());
    m_shown = 0;
    const bool isSearching = !m_filter.empty() || m_onlyChanged;
    const std::vector<SettingSection>& sections = GetSettings().Sections();
    for (size_t i = 0; i < sections.size(); ++i) {
        if (!isSearching && i != m_section) continue;
        if (std::ranges::none_of(sections[i].settings, [&](const Setting& setting) { return IsShown(setting); })) continue;
        PushText(GetFonts().bold, metric::kHeading);
        ImGui::TextUnformatted(sections[i].title.c_str());
        ImGui::PopFont();
        ImGui::Spacing();
        for (const Setting& setting : sections[i].settings)
            if (IsShown(setting)) DrawSetting(app, setting), ++m_shown;
        ImGui::Spacing();
    }
    ImGui::EndDisabled();
    if (!isSearching && sections[m_section].title == "Storage") app.storagePage.Draw(app);
    if (m_shown == 0) EmptyState(icon::kSearch, "No setting found", m_onlyChanged ? "Nothing was changed here" : "Try another word");
}

/// Name and explanation at the left, control and reset at the right, and a mark when this layer changes it.
void SettingsEditor::DrawSetting(App& app, const Setting& setting) {
    ImGui::PushID(setting.id.c_str());
    const ImVec2 from = ImGui::GetCursorPos();
    const float width = std::min(ImGui::GetContentRegionAvail().x, Px(kWidestList)), control = width - Px(kControlWidth + kResetWidth);
    ImGui::SetCursorPos({from.x + Px(12), from.y + Px(5)});
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(from.x + control - Px(16));
    NameRow(setting.title);
    ImGui::TextUnformatted(setting.title.c_str());
    Tooltip(setting.id.c_str());
    if (!setting.detail.empty()) Muted(setting.detail.c_str());
    if (setting.id == "updates.look" && !app.releases.WhyOff().empty()) ImGui::TextUnformatted(app.releases.WhyOff().c_str());
    DrawOrigin(setting);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    const float height = std::max(ImGui::GetItemRectSize().y + Px(12), ImGui::GetFrameHeight() + Px(8));
    if (IsChanged(setting)) {
        const ImVec2 corner = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddRectFilled({corner.x - Px(12), corner.y - Px(2)}, {corner.x - Px(9), corner.y + height - Px(10)}, color::kBlue, Px(1));
    }

    ImGui::SetCursorPos({from.x + control, from.y + Px(2)});
    ImGui::SetNextItemWidth(Px(kControlWidth));
    DrawControl(app, setting);
    if (IsChanged(setting)) {
        ImGui::SetCursorPos({from.x + width - Px(metric::kAction), from.y + Px(2)});
        const SettingValue* shared = m_layer == SettingLayer::Project ? GetSettings().InWorkspace(setting) : nullptr;
        const std::string below = TextOf(setting, shared ? *shared : GetSettings().ValueIn(m_layer == SettingLayer::Project ? SettingLayer::Editor : SettingLayer::Default, setting));
        if (IconButton("reset", icon::kRotateCcw, std::format("Go back to {}: {}", shared ? "the workspace file" : m_layer == SettingLayer::Project ? "the user" : "the default", below).c_str())) Reset(setting);
    }
    ImGui::SetCursorPos({from.x, from.y + height});
    ImGui::Dummy({1, 0});
    ImGui::PopID();
}

/// Says when the value in use is not the one of this list.
void SettingsEditor::DrawOrigin(const Setting& setting) {
    if (m_layer == SettingLayer::Editor && GetSettings().Origin(setting.id) == SettingLayer::Project)
        Tinted(("This folder uses " + TextOf(setting, GetSettings().ValueIn(SettingLayer::Project, setting))).c_str(), color::kGold);
    if (m_layer == SettingLayer::Project && !IsChanged(setting) && GetSettings().InWorkspace(setting)) Muted("From the workspace file");
    if (setting.type != SettingType::Keys) return;
    const std::string others = SameKeys(setting, GetSettings().Text(setting.id));
    if (!others.empty()) Tinted(("Same keys as " + others).c_str(), color::kGold);
}

// ─── Controls ───────────────────────────────────────────────────────────────

void SettingsEditor::DrawControl(App& app, const Setting& setting) {
    const SettingValue& value = GetSettings().ValueIn(m_layer, setting);
    switch (setting.type) {
    case SettingType::Switch: {
        bool isOn = std::get<bool>(value);
        if (Checkbox("##value", &isOn)) Change(setting, isOn);
        break;
    }
    case SettingType::Number: DrawNumber(setting); break;
    case SettingType::Choice: {
        const std::string current = std::get<std::string>(value);
        if (!BeginSelect("##value", current.c_str())) break;
        for (const std::string& option : setting.options)
            if (!IsHiddenOption(setting.id, option) && ImGui::Selectable(option.c_str(), option == current)) Change(setting, option);
        ImGui::EndCombo();
        break;
    }
    case SettingType::Keys: DrawKeys(app, setting); break;
    case SettingType::Text: {
        if (setting.id != "agent.model") {
            const std::string before = std::get<std::string>(value);
            DrawText(setting);
            if (setting.id == "agent.acp-agents" && GetSettings().Text("agent.acp-agents") != before) app.chat.FindProgram();
            break;
        }
        const std::string current = std::get<std::string>(value);
        const std::string provider = GetSettings().Text("agent.provider");
        const ProviderSpec* spec = app.chat.shared.FindProviderByName(provider);
        const std::string providerId = spec && !spec->program.empty() ? spec->id
                                       : !app.chat.shared.InstalledProviders().empty() ? app.chat.shared.InstalledProviders().front()->id
                                                                                       : std::string("claude");
        const bool isClaude = providerId == "claude";
        const auto& loaded = app.chat.shared.ModelsOf(providerId);
        std::vector<std::pair<std::string, std::string>> choices = {{"", "Default model"}};
        if (!loaded.empty()) {
            for (const ModelChoice& model : loaded)
                if (!model.value.empty()) choices.emplace_back(model.value, model.name.empty() ? model.value : model.name);
        } else if (isClaude) {
            choices.emplace_back("opus", "Opus");
            choices.emplace_back("sonnet", "Sonnet");
            choices.emplace_back("haiku", "Haiku");
        }
        const auto match = std::ranges::find(choices, current, &std::pair<std::string, std::string>::first);
        const std::string shown = match != choices.end() ? match->second : current;
        if (!BeginSelect("##value", shown.c_str())) break;
        for (const auto& [id, label] : choices) {
            if (ImGui::Selectable(label.c_str(), id == current)) Change(setting, id);
            if (!id.empty() && id != label) Tooltip(id.c_str());
        }
        if (!current.empty() && match == choices.end())
            if (ImGui::Selectable(current.c_str(), true)) Change(setting, current);
        ImGui::EndCombo();
        break;
    }
    }
}

/// Counts when the typing ends, as a number does.
void SettingsEditor::DrawText(const Setting& setting) {
    if (m_typing != setting.id) m_typedText = std::get<std::string>(GetSettings().ValueIn(m_layer, setting));
    std::string shown = m_typedText;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    ImGui::InputText("##value", &shown);
    ImGui::PopStyleVar();
    if (ImGui::IsItemActive()) m_typing = setting.id, m_typedText = shown;
    if (!ImGui::IsItemDeactivated()) return;
    if (ImGui::IsItemDeactivatedAfterEdit()) Change(setting, shown);
    m_typing.clear();
}

/// Less, the number and more. A typed number counts when the typing ends, because "1" on the way to "16" is not a choice.
void SettingsEditor::DrawNumber(const Setting& setting) {
    const double value = std::get<double>(GetSettings().ValueIn(m_layer, setting));
    const auto change = [&](double wanted) { Change(setting, std::clamp(wanted, setting.minimum, setting.maximum)); };
    if (IconButton("less", icon::kMinus, "Less", false, value > setting.minimum)) change(value - setting.step);
    ImGui::SameLine(0, Px(metric::kGap));
    double shown = m_typing == setting.id ? m_typed : value;
    ImGui::SetNextItemWidth(Px(kControlWidth - 2 * (metric::kAction + metric::kGap)));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1);
    ImGui::InputDouble("##value", &shown, 0, 0, ("%.10g " + (setting.unit == "%" ? "%%" : setting.unit)).c_str(), ImGuiInputTextFlags_AutoSelectAll);
    ImGui::PopStyleVar();
    Tooltip(std::format("From {:.10g} to {:.10g} {}", setting.minimum, setting.maximum, setting.unit).c_str());
    if (ImGui::IsItemActive()) m_typing = setting.id, m_typed = shown;
    if (ImGui::IsItemDeactivated()) {
        if (ImGui::IsItemDeactivatedAfterEdit()) change(shown);
        m_typing.clear();
    }
    ImGui::SameLine(0, Px(4));
    if (IconButton("more", icon::kPlus, "More", false, value < setting.maximum)) change(value + setting.step);
}

/// A press starts to listen, and the next keys become the shortcut.
void SettingsEditor::DrawKeys(App& app, const Setting& setting) {
    const std::string keys = std::get<std::string>(GetSettings().ValueIn(m_layer, setting));
    const bool isRecording = m_recording == setting.id;
    if (ImGui::Button(((isRecording ? "Press the keys" : keys.empty() ? "None" : ShownKeys(keys)) + "###keys").c_str(), {Px(kControlWidth), 0})) m_recording = isRecording ? "" : setting.id;
    Tooltip("Press to change. Then Esc gives up and Backspace leaves it without keys");
    if (!isRecording) return;
    app.isRecordingKeys = true;
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsItemHovered()) return m_recording.clear();
    const ImGuiKeyChord pressed = PressedKeys();
    if (pressed == ImGuiKey_None) return;
    if (pressed == ImGuiKey_Backspace) Change(setting, std::string());
    else if (pressed != ImGuiKey_Escape) Change(setting, NameOfKeys(pressed));
    m_recording.clear();
}

} // namespace next
