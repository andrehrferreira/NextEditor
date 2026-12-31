#include "lsp/rename_box.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "platform/host.h"
#include "platform/json_text.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <imgui.h>
#include <imgui_stdlib.h>

namespace next {
namespace {

constexpr const char* kTitle = "Rename";
constexpr std::size_t kLongestName = 200;
constexpr std::size_t kRowsShown = 12;

bool IsInName(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_' || static_cast<unsigned char>(letter) >= 0x80; }

std::string NameAt(const std::string& line, int column) {
    std::size_t from = std::min(static_cast<std::size_t>(column), line.size()), to = from;
    while (from > 0 && IsInName(line[from - 1])) --from;
    while (to < line.size() && IsInName(line[to])) ++to;
    return line.substr(from, to - from);
}

std::string CountOf(std::size_t count, const char* one) { return std::format("{} {}{}", count, one, count == 1 ? "" : "s"); }

} // namespace

void RenameBox::Open(App& app) {
    auto* code = dynamic_cast<CodeEditor*>(app.ActiveEditor());
    if (!code) return;
    const Position at = code->Buffer().cursor;
    const std::string name = NameAt(code->Buffer().Lines()[static_cast<std::size_t>(at.line)], at.column);
    if (name.empty()) return app.Notify(LogLevel::Info, "Editor", "The cursor is not in a name");
    Close();
    m_stage = Stage::Name, m_takesFocus = true;
    m_editor = app.ActiveDocument()->editor, m_at = at, m_revision = code->Buffer().Revision();
    m_old = m_new = name;
}

void RenameBox::Close() {
    ++m_number; // an answer that still comes is of nobody
    m_stage = Stage::Closed;
    m_planning.Drop();
    m_plan.clear(), m_problem.clear(), m_editor.reset();
}

void RenameBox::Ask(App& app) {
    const std::shared_ptr<Editor> held = m_editor.lock();
    m_problem.clear();
    if (m_new.empty() || m_new == m_old) return;
    if (m_new.size() > kLongestName) return void(m_problem = "This name is too long");
    auto* code = static_cast<CodeEditor*>(held.get());
    if (!code || code->Buffer().Revision() != m_revision) return void(m_problem = "The text changed. Close this and begin again");
    ++m_number;
    if (app.servers.AskRename(app, *code, m_at, m_new, m_number)) m_stage = Stage::Waiting;
    else m_problem = "The language server can not answer now. Try again";
}

void RenameBox::Take(App& app, int number, const LanguageClient::Answer& answer, std::vector<GivenText> given) {
    if (number != m_number || m_stage != Stage::Waiting) return;
    if (!answer) return void((m_problem = "The language server says no: " + answer.error(), m_stage = Stage::Name, m_takesFocus = true));
    m_planning.Start([answer = *answer, folder = app.folder, given = std::move(given), tab = IndentSize()]() -> std::expected<std::vector<FileChanges>, std::string> {
        try {
            return PlanOf(answer, folder, given, tab);
        } catch (const std::exception& problem) { // a file that goes away while it is read
            return std::expected<std::vector<FileChanges>, std::string>(std::unexpect, problem.what());
        }
    });
}

std::string RenameBox::Change(App& app) {
    const std::string front = app.HasDocument() ? app.ActiveDocument()->Name() : "";
    std::vector<std::pair<std::shared_ptr<Editor>, const FileChanges*>> all;
    std::string problem;
    for (const FileChanges& file : m_plan) { // first all of them are looked at, so that a rename is whole or not at all
        const std::string name = app.servers.NameOf(app, file.path);
        CodeEditor* code = IsStillThere(file.path, app.folder) && app.OpenDocument(name) ? dynamic_cast<CodeEditor*>(app.ActiveEditor()) : nullptr;
        if (!code || !code->CanSave() || code->Buffer().Text() != file.text) {
            problem = file.path + " is not any more as the language server read it, so nothing was renamed. Close this and begin again";
            break;
        }
        all.emplace_back(app.ActiveDocument()->editor, &file);
    }
    if (problem.empty())
        for (const auto& [editor, file] : all) static_cast<CodeEditor*>(editor.get())->Buffer().ReplaceMany(file->changes, "Rename");
    if (!front.empty()) app.OpenDocument(front);
    return problem;
}

void RenameBox::DrawFiles() const {
    ImGui::TextWrapped("%s", std::format("{} becomes {}: {} in {}. The files open in tabs and are not saved yet.", m_old, m_new, CountOf(m_places, "place"), CountOf(m_plan.size(), "file")).c_str());
    ImGui::Spacing();
    const float row = ImGui::GetTextLineHeightWithSpacing();
    ImGui::BeginChild("##files", {0, row * static_cast<float>(std::min(m_plan.size(), kRowsShown)) + Px(4)});
    for (const FileChanges& file : m_plan) {
        ImGui::TextUnformatted(file.path.c_str());
        NameItem(file.path);
        ImGui::SameLine();
        Muted(std::to_string(file.changes.size()).c_str());
    }
    ImGui::EndChild();
}

void RenameBox::Draw(App& app) {
    if (m_stage == Stage::Closed) return;
    if (auto plan = m_planning.Take()) {
        m_stage = Stage::Name;
        if (!*plan) m_problem = "It was not renamed: " + plan->error();
        else if ((*plan)->empty()) m_problem = "The language server found nothing to rename here";
        else {
            m_plan = std::move(**plan), m_stage = Stage::Files, m_places = 0;
            for (const FileChanges& file : m_plan) m_places += file.changes.size();
        }
        m_takesFocus = m_stage == Stage::Name;
    } else if (m_planning.IsWorking()) app.host.WakeIn(0.03);
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(520), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool isOver = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        bool isGiven = false;
        if (m_stage == Stage::Files) DrawFiles();
        else {
            ImGui::TextWrapped("The new name of %s", m_old.c_str());
            ImGui::BeginDisabled(m_stage == Stage::Waiting);
            if (m_stage == Stage::Name && std::exchange(m_takesFocus, false)) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-1);
            isGiven = ImGui::InputText("##new-name", &m_new, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            ImGui::EndDisabled();
            if (m_stage == Stage::Waiting) Muted("Looking for the places...");
        }
        if (!m_problem.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, color::kGold);
            ImGui::TextWrapped("%s", m_problem.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::Spacing();
        ImGui::BeginDisabled(m_stage == Stage::Waiting || (m_stage == Stage::Files && !m_problem.empty()));
        const bool isPressed = TextButton(icon::kCheck, m_stage == Stage::Files ? "Rename in These Files" : "Show the Files", true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        isOver = TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
        if (!isOver && m_stage == Stage::Name && (isPressed || isGiven)) Ask(app);
        else if (!isOver && m_stage == Stage::Files && isPressed) {
            m_problem = Change(app);
            isOver = m_problem.empty();
            if (isOver) app.Notify(LogLevel::Info, "Editor", std::format("{} is now {}: {} in {}, not saved yet", m_old, m_new, CountOf(m_places, "place"), CountOf(m_plan.size(), "file")));
        }
        if (isOver) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (isOver) Close();
}

std::string RenameBox::State() const {
    constexpr const char* kStages[] = {"closed", "name", "waiting", "files"};
    Json files = Json::array();
    for (const FileChanges& file : m_plan) files.push_back({file.path, file.changes.size()});
    return Json{{"stage", kStages[static_cast<int>(m_stage)]}, {"files", std::move(files)}, {"problem", m_problem}}.dump();
}

} // namespace next
