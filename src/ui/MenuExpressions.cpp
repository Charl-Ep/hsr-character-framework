#include "Menu.hpp"
#include "Widgets.hpp"
#include "MenuLabels.hpp"

namespace hksr::framework::ui {
void Menu::Expressions(ApplicationService &host, const SceneCharacterStatus &selected) {
    if (!selected.expression)
        return;
    const auto &expression = *selected.expression;
    if (!ImGui::CollapsingHeader(L(UiText::ExpressionProfile), ImGuiTreeNodeFlags_DefaultOpen))
        return;
    const char *preview = T(UiText::ExpressionDefault);
    std::string label;
    if (!expression.requested_default) {
        label = expression.requested_pose;
        for (const auto &choice : expression.choices)
            if (choice.id == expression.requested_pose) {
                label = choice.display_name;
                break;
            }
        preview = label.c_str();
    }
    ImGui::BeginDisabled(selected.deleting || expression.closing);
    if (ImGui::BeginCombo(L(UiText::ExpressionRequest), preview)) {
        if (ImGui::Selectable(T(UiText::ExpressionDefault), expression.requested_default))
            Post(host, SelectCharacterExpression{selected.id, {std::nullopt, .15f}});
        for (const auto &choice : expression.choices) {
            ImGui::PushID(choice.id.c_str());
            if (ImGui::Selectable(choice.display_name.c_str(),
                                  !expression.requested_default && expression.requested_pose == choice.id))
                Post(host, SelectCharacterExpression{selected.id, {choice.id, .15f}});
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", T(UiText::ExpressionMemory));
    if (expression.native.phase == api::ExpressionProfilePhase::Waiting ||
        expression.native.phase == api::ExpressionProfilePhase::Prepared ||
        expression.native.phase == api::ExpressionProfilePhase::Empty)
        Text(T(UiText::ExpressionWaiting));
    for (const auto &error : expression.native.errors)
        Text(error);
    ImGui::Separator();
}
} // namespace hksr::framework::ui
