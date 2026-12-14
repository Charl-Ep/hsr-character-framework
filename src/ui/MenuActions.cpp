#include "Menu.hpp"
#include "MenuLabels.hpp"
#include "Widgets.hpp"
#include "CharacterStatus.hpp"
#include <hksr/framework/application/CharacterTasks.hpp>

namespace hksr::framework::ui {
void Menu::Actions(ApplicationService &host, const ApplicationSnapshot &snapshot,
                   const SceneCharacterStatus &selected) {
    ImGui::TextUnformatted(T(UiText::PlaybackSpeed));
    ImGui::SameLine();
    for (unsigned rate : {1u, 2u}) {
        if (ImGui::RadioButton(rate == 1 ? "1x" : "2x", selected.playback_rate == rate))
            Post(host, SetCharacterPlaybackRate{selected.id, rate});
        if (rate == 1)
            ImGui::SameLine();
    }
    Expressions(host, selected);
    const auto& caps = selected.capabilities;
    for (const auto &error : selected.action_package_errors)
        Text(error);
    if (action_actor_ != actor_ || action_generation_ != selected.creations) {
        action_actor_ = actor_;
        action_generation_ = selected.creations;
        const auto domain = (selected.handoff && selected.handoff->ready_domain)
                                ? *selected.handoff->ready_domain
                                : caps.default_domain;
        action_view_ = domain == ActionDomain::Battle ? ActionView::Battle : ActionView::Exploration;
    }
    if (!caps.has_exploration && action_view_ == ActionView::Exploration)
        action_view_ = ActionView::Battle;
    if (!caps.has_battle && action_view_ == ActionView::Battle)
        action_view_ = ActionView::Exploration;
    const bool show_category_bar = (caps.has_exploration && caps.has_battle)
#if HKSR_DEVELOPMENT
                                   || true
#endif
        ;
    if (show_category_bar) {
        bool first_category = true;
        auto category = [&](UiText label, ActionView view) {
            if (!first_category)
                ImGui::SameLine();
            first_category = false;
            if (ImGui::RadioButton(L(label), action_view_ == view))
                action_view_ = view;
        };
        if (caps.has_exploration)
            category(UiText::Exploration, ActionView::Exploration);
        if (caps.has_battle)
            category(UiText::Battle, ActionView::Battle);
#if HKSR_DEVELOPMENT
        category(UiText::ActionPreviews, ActionView::Preview);
#endif
    }
#if HKSR_DEVELOPMENT
    ImGui::Checkbox(L(UiText::ShowUnavailableTasks), &show_unavailable_tasks_);
#endif
    bool playing = false;
    if (selected.tasks) {
        const auto& control = selected.tasks->control;
        std::set<std::string> errors{CharacterStatus(snapshot, selected, language_).error};
        auto error = [&](const std::string& message) {
            if (!message.empty() && errors.insert(message).second)
                Text(message);
        };
        error(control.status.error);
        if (control.status.input) {
            error(control.status.input->error);
            if (control.status.input->execution)
                for (const auto& issue : control.status.input->execution->issues)
                    error(issue);
        }
        error(control.preparation_error);
        const auto& playback = control.status;
        playing = playback.pending || control.preparing ||
                  (playback.execution && playback.execution->phase != TaskExecutionPhase::Finished);
    }
    ImGui::BeginDisabled(!selected.active);
    if (ImGui::Button(L(UiText::ReturnToDefaultState)))
        Post(host, ReturnToDefaultState{actor_});
    if (playing) {
        ImGui::SameLine();
        if (ImGui::Button(L(UiText::FinishTask)))
            Post(host, ControlCharacterTask{actor_, selected.creations, {TaskControlOperation::Finish, {}}});
        ImGui::SameLine();
        if (ImGui::Button(L(UiText::CancelTask)))
            Post(host, ControlCharacterTask{actor_, selected.creations, {TaskControlOperation::Cancel, {}}});
    }
    ImGui::EndDisabled();
    const auto entries = CharacterTasks(snapshot, actor_, LanguageCode(language_));
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##action-filter", T(UiText::SearchActions), action_filter_, sizeof(action_filter_));
    const auto* current = snapshot.catalog ? snapshot.catalog->Actions(actor_) : nullptr;
    ImGui::BeginChild("action-list", {0, std::max(100.0f, ImGui::GetContentRegionAvail().y - 30)});
    int shown = 0;
    for (const auto& original : entries) {
        const auto entry = task_settings_.Apply(variant_settings_.Apply(original, actor_, selected.creations));
        if (!ActionVisible(entry, caps, action_view_, HKSR_DEVELOPMENT != 0, show_unavailable_tasks_))
            continue;
        auto label = entry.recovery ? std::string(T(UiText::RecoverReaction)) + " · " + entry.label : entry.label;
        if (entry.kind == CharacterTaskKind::Idle)
            label = std::string(T(UiText::IdleState)) + " · " + label;
        auto detail = entry.detail;
        if (entry.kind == CharacterTaskKind::Reaction)
            detail += "\n" + std::string(T(UiText::ReactionScope));
        for (const auto& source : entry.sources)
            detail += "\n" + source.document + " · " + source.field;
        for (const auto& reason : entry.query.reasons)
            detail += "\n" + reason.source + ": " + reason.detail;
        if (!SourceMatches(label + " " + detail, action_filter_))
            continue;
        ++shown;
        ImGui::PushID(ActionRowIdentity(entry).c_str());
        const bool settings = HasTaskVariants(entry) ||
                              (HasEditableTaskInputs(entry, HKSR_DEVELOPMENT != 0 && show_technical_inputs_) &&
                               std::holds_alternative<ControlCharacterTask>(entry.command));
        const float settings_width = settings ? ImGui::GetTextLineHeight() + 12 : 0;
        const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x -
                                               (settings ? settings_width + ImGui::GetStyle().ItemSpacing.x : 0));
        ImGui::BeginDisabled(!ActionCanRequest(entry));
        if (ImGui::Selectable(label.c_str(), false, 0, {width, ImGui::GetTextLineHeight() + 12}))
            Post(host, entry.command);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
            (!detail.empty() || ImGui::CalcTextSize(label.c_str()).x > width)) {
            BeginHelp();
            Text(label);
            Text(detail);
            EndHelp();
        }
        ImGui::EndDisabled();
        if (settings) {
            ImGui::SameLine();
            if (GearButton("##settings", {settings_width, settings_width}, language_))
                OpenTaskInputs(entry);
        }
        ImGui::PopID();
    }
    if (!shown)
        ImGui::TextWrapped("%s", T(UiText::NoActionMatches));
    ImGui::EndChild();
    if (current && !current->actions.finished)
        ImGui::TextDisabled("%s", T(UiText::ReadingActions));
    if (variant_inputs_)
        VariantInputs(snapshot);
}
}
