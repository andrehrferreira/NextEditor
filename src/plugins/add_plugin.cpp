#include "plugins/add_plugin.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>
#include <imgui_stdlib.h>

namespace next {
namespace {

constexpr const char* kTitle = "Add a plugin";

std::string Trimmed(std::string_view text) {
    const size_t from = text.find_first_not_of(" \t\r\n\""), to = text.find_last_not_of(" \t\r\n\"");
    return from == std::string_view::npos ? "" : std::string(text.substr(from, to - from + 1));
}

void Wrapped(const std::string& text, ImU32 tint) {
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

} // namespace

void DrawPermissions(const std::vector<std::string>& asked, const std::vector<std::string>& given) {
    for (const PluginPermission& each : kPluginPermissions) {
        if (!std::ranges::contains(asked, each.name)) continue;
        const bool isNew = !std::ranges::contains(given, each.name);
        Wrapped(Labeled(isNew ? icon::kShieldCheck : icon::kCheck, isNew ? std::format("New: {}", each.meaning) : each.meaning), isNew ? color::kGold : color::kMuted);
    }
}

const char* AddPlugin::Step() const { return !m_visible ? "closed" : m_reading.IsWorking() ? "reading" : m_package ? "review" : "ask"; }

void AddPlugin::Draw(App& app) {
    if (m_open) {
        ImGui::OpenPopup(kTitle);
        m_text.clear(), m_problem.clear(), m_reading.Drop(), m_picking.Drop();
        m_package = std::exchange(m_update, std::nullopt);
        m_isUpdate = m_package.has_value();
        m_open = false;
    }
    Receive();
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(560), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool keep = true;
    m_visible = ImGui::BeginPopupModal(kTitle, &keep, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (m_visible) {
        if (m_package) DrawReview(app);
        else DrawQuestion(app);
        if (ImGui::Shortcut(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void AddPlugin::Receive() {
    if (std::optional<PluginDownload> result = m_reading.Take()) m_package = std::move(result->package), m_problem = std::move(result->problem);
    if (const std::optional<std::filesystem::path> file = m_picking.Take(); file && !file->empty()) {
        m_text = PathText(*file);
        m_problem.clear();
    }
}

void AddPlugin::Read(App& app) {
    const std::string text = Trimmed(m_text);
    m_problem.clear();
    if (text.ends_with(".zip") || text.ends_with(".ZIP")) {
        m_reading.Start([file = PathFrom(text)] {
            PluginDownload result;
            result.package = ReadPluginZip(file, result.problem);
            return result;
        });
    } else if (const std::filesystem::path folder = PathFrom(text); folder.is_absolute()) {
        m_reading.Start([folder] {
            PluginDownload result;
            result.package = ReadPluginFolder(folder, result.problem);
            return result;
        });
    } else if (const std::string repository = RepositoryOf(text); !repository.empty()) {
        m_reading.Start([github = app.plugins.github, repository] { return github.Download(repository); });
    } else {
        m_problem = "Write the address of a repository, like https://github.com/you/your-plugin, or the path of a folder or of a .zip";
    }
}

void AddPlugin::DrawQuestion(App& app) {
    const FieldRow row;
    const bool isReading = m_reading.IsWorking();
    Muted("Repository on GitHub, or a folder or .zip on this computer");
    ImGui::BeginDisabled(isReading);
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1);
    const bool entered = ImGui::InputTextWithHint("##source", "https://github.com/you/your-plugin", &m_text, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::BeginDisabled(m_picking.IsWorking());
    if (TextButton(icon::kFolderOpen, "Choose folder")) app.host.PickFolder(m_picking);
    ImGui::SameLine();
    if (TextButton(icon::kPackage, "Choose .zip")) app.host.PickFile(m_picking, L"Plugin (*.zip)", L"*.zip");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (isReading) Tinted(Labeled(icon::kLoaderCircle, "Reading").c_str(), color::kBlue);
    else if (!m_problem.empty()) Wrapped(Labeled(icon::kCircleAlert, m_problem), color::kRed);
    else Wrapped(std::format("It needs a file {} at its root, with id, name, version and entry. Nothing runs before you confirm.", kPluginManifest), color::kFaint);
    ImGui::Spacing();
    ImGui::BeginDisabled(isReading || Trimmed(m_text).empty());
    if (TextButton(icon::kSearch, "Read the plugin", true) || (entered && !isReading)) Read(app);
    ImGui::EndDisabled();
}

void AddPlugin::DrawReview(App& app) {
    const PluginPackage& package = *m_package;
    PushText(GetFonts().bold, metric::kHeading);
    ImGui::TextUnformatted(package.name.c_str());
    ImGui::PopFont();
    Wrapped(package.description, color::kMuted);
    ImGui::Spacing();
    ReadOnlyField("Version", package.version.c_str());
    ReadOnlyField("From", (IsRepository(package.source) ? "github.com/" + package.source : package.source).c_str());
    ReadOnlyField("Runs", package.entry.c_str());
    const Plugin* old = app.plugins.Find(package.id);
    if (!old) FieldLabel("Add"), ChoosePluginPlace(app, m_place);
    ReadOnlyField("Goes to", std::format("{}, with {} files", app.plugins.FolderOf(app, package.id, m_place), package.files.size()).c_str());
    ImGui::Spacing();
    DrawPermissions(package.permissions, old ? old->given : std::vector<std::string>());
    Wrapped(Labeled(icon::kTriangleAlert, "It runs on this computer with the same access as you. Add only what you made, or trust."), color::kGold);
    ImGui::Spacing();
    const std::string action = old ? std::format("Replace version {}", old->version) : "Add";
    if (TextButton(icon::kPlus, action.c_str(), true) && app.plugins.Add(app, package, m_place, m_isUpdate)) return m_package.reset(), ImGui::CloseCurrentPopup();
    ImGui::SameLine();
    if (m_isUpdate) {
        if (TextButton(icon::kX, "Keep the old one")) ImGui::CloseCurrentPopup();
    } else if (TextButton(icon::kUndo2, "Back")) {
        m_package.reset();
    }
}

} // namespace next
