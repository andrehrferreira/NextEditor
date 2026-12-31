#include "rulebook/rulebook.h"
#include "app/app.h"
#include "settings/settings.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <format>
#include <imgui.h>
#include <vector>

namespace next {
namespace {

constexpr const char* kSource = "Rulebook";

/// Order of the options of "rulebook.install".
enum class When { Always, Ask, Never };

When WhenToInstall() { return static_cast<When>(GetSettings().Choice("rulebook.install")); }

std::string Listed(const char* title, const std::vector<std::string>& files) {
    std::string text;
    for (const std::string& file : files) text += (text.empty() ? "" : ", ") + file;
    return text.empty() ? "" : std::format("\n{}: {}", title, text);
}

} // namespace

void Rulebook::Open(App& app, const std::filesystem::path& store) {
    m_store = store;
    if (store.empty()) return;
    for (const std::string& text : FinishInstalls(store)) app.Notify(LogLevel::Warning, kSource, text);
}

void Rulebook::Look(const App& app) {
    m_hasLooked = true, m_isAsking = false, m_reason.clear();
    if (!app.HasFolder() || m_installing.IsWorking()) return;
    m_state = State::Looking;
    m_looking.Start([folder = app.folder] { return Found{FindRulebook(), LookAtFolder(folder)}; });
}

void Rulebook::Install(const App& app) {
    if (!app.HasFolder() || !m_program.IsFound() || m_installing.IsWorking()) return;
    m_state = State::Installing, m_isAsking = false, m_reason.clear();
    m_installing.Start([program = m_program, folder = app.folder, store = m_store] { return InstallRulebook(program, folder, store); });
}

void Rulebook::Update(App& app) {
    if (!m_hasLooked) Look(app);
    if (std::optional<Found> found = m_looking.Take()) Take(app, std::move(*found));
    if (const std::optional<RulebookInstall> install = m_installing.Take()) Take(app, *install);
}

void Rulebook::Take(App& app, Found found) {
    m_program = std::move(found.program);
    m_reason = found.folder.never;
    if (found.folder.isInstalled) return void(m_state = State::Installed);
    if (!m_reason.empty()) return void(m_state = State::Refused);
    m_state = m_program.IsFound() ? State::Missing : State::NoProgram;
    const When when = WhenToInstall();
    if (when == When::Never) return;
    if (!m_program.IsFound()) return app.Notify(LogLevel::Info, kSource, std::format("This folder has no rulebook, and this computer does not have its program. To have it: {}", kRulebookSetup));
    if (when == When::Always) Install(app);
    else m_isAsking = true;
}

void Rulebook::Take(App& app, const RulebookInstall& install) {
    const std::string files = Listed("New files", install.made) + Listed("Changed files", install.changed);
    m_state = install.problem.empty() ? State::Installed : State::Failed;
    m_reason = install.problem;
    if (install.problem.empty()) app.Notify(LogLevel::Info, kSource, std::format("Rulebook {} was installed in this folder.{}", m_program.version, files));
    else app.Notify(LogLevel::Warning, kSource, std::format("The rulebook was not installed. {}{}", install.problem, files));
    if (!files.empty()) app.ScanNow();
}

void Rulebook::DrawQuestion(App& app) {
    constexpr const char* kTitle = "Install the rulebook";
    if (!m_isAsking) return;
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(500), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("%s has no rulebook. It gives every AI the same directives, and keeps the lessons and the memory of the project. It writes AGENTS.md, CLAUDE.md, .rulebook, .claude, .mcp.json, .gitignore and .github/workflows; the text that you have there stays.", app.ProjectName().c_str());
        ImGui::Spacing();
        bool isDone = ImGui::Shortcut(ImGuiKey_Escape);
        if (TextButton(icon::kDownload, "Install", true)) Install(app), isDone = true;
        ImGui::SameLine();
        if (TextButton(icon::kX, "Not now")) isDone = true;
        if (isDone) m_isAsking = false, ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

} // namespace next
