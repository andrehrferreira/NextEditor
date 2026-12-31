#include "app/app.h"
#include "app/panels.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <format>

namespace next {
namespace {

/// Conversations that the question about the work lists.
constexpr size_t kListedWorks = 6;

/// Saves what is listed. What cannot be saved stays open, with its message.
void SaveAll(App& app, const std::string& only) {
    for (size_t i = 0; i < app.documents.size(); ++i)
        if (!only.empty() && app.documents[i].Name() != only) continue;
        else if (const std::shared_ptr<Editor> editor = app.documents[i].editor; editor && editor->IsDirty() && editor->CanSave()) editor->Save(app);
}

/// The person closes a window in which something works. It follows the work, which can end while the question is open.
void DrawWorks(App& app, bool& goes, bool& stays) {
    const std::vector<std::string> works = app.chat.Works();
    Muted(works.empty() ? "The work has ended in the meantime." : "This stops when the window closes:");
    ImGui::PushTextWrapPos(0);
    for (size_t i = 0; i < std::min(works.size(), kListedWorks); ++i) {
        ImGui::Bullet();
        ImGui::TextUnformatted(works[i].c_str());
        NameItem(works[i]);
    }
    ImGui::PopTextWrapPos();
    if (works.size() > kListedWorks) Muted(std::format("and {} more", works.size() - kListedWorks).c_str());
    ImGui::Spacing();
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    stays = TextButton(icon::kCheck, "Stay", true);
    ImGui::SameLine();
    goes = TextButton(icon::kX, "Close");
    for (const ImGuiKey key : {ImGuiKey_Escape, ImGuiKey_Enter, ImGuiKey_KeypadEnter}) stays |= ImGui::Shortcut(key);
    goes &= !stays; // Enter stays, wherever the keyboard is
}

void DrawFiles(App& app, bool& goes, bool& stays) {
    Muted("Your changes will be lost if you do not save them:");
    for (const std::string& name : app.Unsaved(app.leaving->only)) ImGui::BulletText("%s", name.c_str() + (IsUntitled(name) ? kUntitled.size() : 0));
    ImGui::Spacing();
    bool& isSaving = app.leaving->isSaving;
    if (!isSaving && TextButton(icon::kSave, "Save", true)) SaveAll(app, app.leaving->only), isSaving = true;
    if (isSaving) {
        if (app.IsChoosingPlaces()) return Muted("Choose where they go");
        goes = app.Unsaved(app.leaving->only).empty();
        stays = !goes;
        return;
    }
    ImGui::SameLine();
    goes |= TextButton(icon::kTrash2, "Don't Save");
    ImGui::SameLine();
    stays |= TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
}

} // namespace

void DrawUnsaved(App& app) {
    if (!app.leaving) return;
    const char* const title = app.leaving->isAboutWork ? "Claude is at work here. Close anyway?" : "Do you want to save the changes?";
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(FrontViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(560), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool goes = false, stays = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        app.leaving->isAboutWork ? DrawWorks(app, goes, stays) : DrawFiles(app, goes, stays);
        if (goes || stays) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (!goes && !stays) return;
    const std::function<void(App&)> then = std::move(app.leaving->then);
    app.leaving.reset();
    if (goes) then(app);
}

} // namespace next
