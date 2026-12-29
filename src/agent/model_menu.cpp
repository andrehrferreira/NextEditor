#include "agent/model_menu.h"
#include "agent/assistant.h"
#include "app/app.h"
#include "services_page/services_page.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

namespace next {
namespace {

constexpr float kFieldWidth = 230;

} // namespace

void DrawOtherModels(App& app, Assistant& assistant, std::string& typed) {
    if (!kHasOtherModels) return;
    const Conversation& tab = assistant.Active();
    ModelService& others = assistant.shared.others;
    others.Want(); // to know if there is a key
    ImGui::SeparatorText("OpenRouter, an experiment");
    if (!others.HasKey() && !others.IsStarting()) {
        if (MenuEntry("Type the key of OpenRouter...", icon::kKey)) {
            app.OpenDocument(kServicesDocument);
            app.serviceKey.Ask(kOpenRouterAccount, "OpenRouter");
        }
        Tooltip("It pays for each answer, from the credit that you have there");
    }
    std::string chosen;
    ImGui::BeginDisabled(!others.HasKey());
    for (const OtherModel& model : OtherModels()) {
        const bool isUsed = tab.HasOtherModel() && NameOfOtherModel(tab.ModelOfOthers()) == model.name;
        if (MenuEntry(model.name, isUsed ? icon::kCheck : icon::kSparkles) && !isUsed) chosen = model.id;
        Tooltip("Claude Code works with this model in the place of Claude. OpenRouter promises only the models of Anthropic there, so some things may not work");
    }
    ImGui::SetNextItemWidth(Px(kFieldWidth));
    if (ImGui::InputTextWithHint("##other-model", "Another name, as company/model", &typed, ImGuiInputTextFlags_EnterReturnsTrue) && typed.contains('/') && !typed.contains(' ')) {
        chosen = std::exchange(typed, {});
        ImGui::CloseCurrentPopup();
    }
    Tooltip("As in openrouter.ai/models. With [1m] at its end, the model has room for a million tokens and not for 200 thousand");
    ImGui::EndDisabled();
    if (!chosen.empty()) assistant.UseOtherModel(app, chosen), assistant.wantsFocus = true;
}

std::string OtherModelText(const Conversation& tab) {
    const std::string cost = CostText(tab.Cost());
    return "OpenRouter · " + NameOfOtherModel(tab.ModelOfOthers()) + (cost.empty() ? "" : " · " + cost);
}

std::string OtherModelTip(const Assistant& assistant, const Conversation& tab) {
    std::string tip = tab.ModelOfOthers() + " answers this conversation, by OpenRouter. It is an experiment: Claude Code is made for the models of Anthropic";
    const std::string cost = CostText(tab.Cost());
    tip += cost.empty() ? "\nOpenRouter did not say yet what it cost" : "\nThis conversation cost " + cost + " there";
    if (!assistant.shared.others.HasKey()) tip += "\nThere is no key of OpenRouter yet";
    return tip + "\n\nClick to go on with another account or model";
}

} // namespace next
