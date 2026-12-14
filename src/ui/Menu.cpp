#include "Menu.hpp"
#include "MenuLabels.hpp"
#include "Widgets.hpp"
#include "CharacterStatus.hpp"
#include "CurrentMapCharacters.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace hksr::framework::ui {
void Menu::SelectActor(ApplicationService& host, std::uint64_t id) {
    actor_ = id;
    queried_creation_ = 0;
    task_inputs_.reset();
    variant_inputs_.reset();
    look_pending_.reset();
    look_serial_ = 0;
    pose_dirty_ = false;
    edited_actor_ = 0;
    Post(host, ObserveCharacter{id});
    if (id)
        Post(host, BrowseCharacterActions{id});
}
void Menu::BeginSourceRequest(ApplicationService &host, CharacterCommand command,
                              std::shared_ptr<const ModelAssetInput> payload,
                              std::shared_ptr<const ExpressionProfileInput> expression_profile,
                              std::string expression_error, std::optional<PackageLocator> locator,
                              std::shared_ptr<const NpcActionPackage> local_actions,
                              std::string local_actions_error) {
    source_serial_ = Post(host, std::move(command));
    source_replies_.insert(source_serial_);
    if (source_request_)
        Post(host, ReleaseSource{source_request_});
    source_request_ = 0;
    payload_ = std::move(payload);
    expression_profile_ = std::move(expression_profile);
    expression_error_ = std::move(expression_error);
    local_actions_ = std::move(local_actions);
    local_actions_error_ = std::move(local_actions_error);
    package_locator_ = std::move(locator);
}
void Menu::Draw(ApplicationService& host) {
    Draw(host, host.Snapshot());
}
void Menu::Draw(ApplicationService& host, const ApplicationSnapshot& snapshot) {
    std::vector<CommandReply> pending_replies;
    {
        std::lock_guard<std::mutex> lock(replies_->mutex);
        pending_replies.swap(replies_->rows);
    }
    for (const auto& reply : host.TakeReplies())
        pending_replies.push_back(reply);
    for (const auto& reply : pending_replies) {
        if (task_inputs_ && task_inputs_->Reply(reply))
            continue;
        if (source_replies_.erase(reply.serial)) {
            if (reply.serial == source_serial_) {
                if (reply.accepted)
                    source_request_ = reply.source_request;
                else
                    message_ = reply.error;
            } else if (reply.accepted)
                Post(host, ReleaseSource{reply.source_request});
        } else if (!reply.accepted)
            message_ = reply.error;
        else if (reply.serial == create_serial_) {
            SelectActor(host, reply.character);
            create_open_ = false;
        }
        if (reply.serial == look_serial_ && !reply.accepted)
            look_pending_.reset();
    }
    if (package_job_) {
        auto job = package_job_;
        std::lock_guard<std::mutex> lock(job->mutex);
        if (job->done) {
            package_job_.reset();
            if (job->package) {
                if (job->package_locator && !job->package_locator->descriptor_file.empty()) {
                    const auto& canonical = job->package_locator->descriptor_file;
                    const std::size_t copy_len = std::min(canonical.size(), sizeof(package_file_) - 1);
                    std::memcpy(package_file_, canonical.data(), copy_len);
                    package_file_[copy_len] = '\0';
                    if (UpsertExternalPackageRecord(external_packages_,
                                                    {job->package->id, job->package->display_name, canonical}))
                        ++external_packages_revision_;
                }
                BeginSourceRequest(host, PrepareSource{*job->package}, job->payload, job->expression_profile,
                                   job->expression_error, job->package_locator, job->local_actions,
                                   job->local_actions_error);
            } else
                message_ = job->error;
        }
    }
    FollowGameLanguage(snapshot.catalog ? snapshot.catalog->text_language : std::string_view{});
    Render(host, snapshot);
}
void Menu::Render(ApplicationService& host, const ApplicationSnapshot& snapshot) {
    // Selection and child windows follow map changes even while the main
    // window is collapsed. No current map means no selected local character.
    const auto* first = FirstCurrentMapCharacter(snapshot);
    const auto* next_actor = FindCurrentMapCharacter(snapshot, actor_);
    if (!next_actor && snapshot.prepared && !snapshot.closing)
        next_actor = first;
    const auto next = next_actor ? next_actor->id : 0;
    if (next != actor_)
        SelectActor(host, next);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {12, 12});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {8, 5});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8, 6});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 5.0f);
    const auto display = ImGui::GetIO().DisplaySize;
    const ImVec2 max_size{std::max(480.0f, display.x - 32), std::max(360.0f, display.y - 32)};
    ImGui::SetNextWindowPos({16, 16}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({std::min(1080.0f, max_size.x), std::min(760.0f, max_size.y)}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({std::min(740.0f, max_size.x), std::min(500.0f, max_size.y)}, max_size);
    if (ImGui::Begin(L(UiText::WindowTitle))) {
        ImGui::TextUnformatted(T(UiText::Title));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", T(UiText::ToggleHint));
        if (settings_error_)
            Text(T(UiText::SettingsNotSaved));
        if (ImGui::Button(L(UiText::MapLayouts)))
            layouts_open_ = true;
        ImGui::SameLine();
        if (ImGui::Button(L(UiText::Formations)))
            formations_open_ = true;
        ImGui::SameLine();
        bool camera_presentations = snapshot.camera_presentations;
        ImGui::BeginDisabled(!snapshot.prepared || snapshot.closing);
        if (ImGui::Checkbox(L(UiText::CameraPresentations), &camera_presentations))
            Post(host, SetCameraPresentations{camera_presentations});
        ImGui::EndDisabled();
        if (!snapshot.prepared)
            ImGui::TextUnformatted(T(UiText::Connecting));
        if (snapshot.closing)
            ImGui::TextUnformatted(T(UiText::Closing));
        if (!message_.empty()) {
            Text(message_);
            if (ImGui::SmallButton(L(UiText::ClearError)))
                message_.clear();
        }
        if (!snapshot.map_error.empty())
            Text(snapshot.map_error);
        ImGui::BeginDisabled(!snapshot.prepared || snapshot.closing);
        if (snapshot.prepared && !snapshot.closing && !requested_) {
            Post(host, RequestCatalog{});
            requested_ = true;
        }
        const float sidebar = std::min(260.0f, ImGui::GetContentRegionAvail().x * 0.30f);
        ImGui::BeginChild("instances", {sidebar, 0}, ImGuiChildFlags_Borders);
        if (ImGui::Button(L(UiText::NewCharacter), {-1, 0}))
            create_open_ = true;
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##instance-filter", T(UiText::SearchInstances), actor_filter_, sizeof(actor_filter_));
        ImGui::Separator();
        const auto* rows = snapshot.catalog && snapshot.catalog->rows ? snapshot.catalog->rows.get() : nullptr;
        for (const auto& row : snapshot.characters) {
            if (!IsCurrentMapCharacter(snapshot, row))
                continue;
            const auto name = ActorName(row.package, rows, language_, row.skin_id,
                                        snapshot.catalog ? snapshot.catalog->skins.get() : nullptr);
            std::string searchable = std::to_string(row.id);
            for (const auto& language : AvailableLanguages())
                searchable += " " +
                              ActorName(row.package, rows, language.value, row.skin_id,
                                        snapshot.catalog ? snapshot.catalog->skins.get() : nullptr) +
                              " " + SourceMode(row.package, language.value);
            if (!SourceMatches(searchable, actor_filter_))
                continue;
            ImGui::PushID(static_cast<int>(row.id));
            const auto label = name + "\n" + SourceMode(row.package, language_) + "###instance";
            const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x - 30 - ImGui::GetStyle().ItemSpacing.x);
            if (ImGui::Selectable(label.c_str(), actor_ == row.id, 0, {width, ImGui::GetTextLineHeight() * 2 + 10}))
                SelectActor(host, row.id);
            if (ImGui::IsItemHovered()) {
                BeginHelp();
                Text(name);
                Text(SourceMode(row.package, language_));
                EndHelp();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x##delete"))
                Post(host, DeleteCharacter{row.id});
            ImGui::PopID();
        }
        if (!first)
            ImGui::TextWrapped("%s", T(UiText::NoInstances));
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("workspace", {0, 0});
        const auto* found = FindCurrentMapCharacter(snapshot, actor_);
        if (!found)
            ImGui::TextWrapped("%s", T(UiText::SelectInstanceHint));
        else {
            const auto& selected = *found;
            Text(ActorName(selected.package, rows, language_, selected.skin_id,
                           snapshot.catalog ? snapshot.catalog->skins.get() : nullptr));
            const auto status = CharacterStatus(snapshot, selected, language_);
#if HKSR_DEVELOPMENT
            if (!status.text.empty()) {
                const float status_width =
                    std::max(1.0f, ImGui::GetContentRegionAvail().x - 2 * ImGui::GetStyle().WindowPadding.x);
                const float status_height = ImGui::CalcTextSize(status.text.c_str(), nullptr, false, status_width).y +
                                            2 * ImGui::GetStyle().WindowPadding.y;
                ImGui::BeginChild("character-status", {0, status_height}, ImGuiChildFlags_Borders,
                                  ImGuiWindowFlags_NoScrollbar);
                Text(status.text);
                ImGui::EndChild();
            }
#endif
            Text(status.error);
            if (selected.interaction) {
                const auto& interaction = *selected.interaction;
                if (interaction.nearby) {
                    const auto choose = [&](std::optional<std::size_t> choice = {}, bool close = false) {
                        Post(host, LocalInteractionChoice{selected.id, selected.creations, interaction.revision,
                                                         choice, close});
                    };
                    if (interaction.conversation) {
                        Text(interaction.text);
                        for (std::size_t i = 0; i < interaction.choices.size(); ++i) {
                            ImGui::PushID(static_cast<int>(i));
                            if (ImGui::Button(interaction.choices[i].c_str()))
                                choose(i);
                            ImGui::PopID();
                        }
                        if (ImGui::Button(L(UiText::Cancel)))
                            choose({}, true);
                    } else if (!interaction.prompt.empty() && ImGui::Button(interaction.prompt.c_str())) {
                        choose();
                    }
                }
                if (!interaction.error.empty())
                    Text(interaction.error);
            }
            if (selected.session) {
                if (selected.active && selected.session->phase == SessionPhase::Active &&
                    queried_creation_ != selected.creations) {
                    queried_creation_ = selected.creations;
                    if (selected.capabilities.has_exploration && !selected.package.UsesIndependentClips() &&
                        (selected.package.construction == ConstructionKind::MapNpc ||
                         !selected.package.action_packages.empty() || !selected.package.actions_file.empty()))
                        Post(host, ReadCharacterNpcActions{actor_});
                    Post(host, BrowseCharacterActions{actor_});
                }
            }
            ImGui::Separator();
            const std::pair<const char*, MenuPage> tabs[] = {{L(UiText::Actions), MenuPage::Actions},
                                                             {L(UiText::PackageSettings), MenuPage::PackageSettings},
                                                             {L(UiText::Controls), MenuPage::Controls}
#if HKSR_DEVELOPMENT
                                                             ,
                                                             {L(UiText::Diagnostics), MenuPage::Diagnostics}
#endif
            };
#if !HKSR_DEVELOPMENT
            if (page_ == MenuPage::Diagnostics)
                page_ = MenuPage::Actions;
#endif
            const bool has_package_settings = !selected.package_settings.empty();
            if (page_ == MenuPage::PackageSettings && !has_package_settings)
                page_ = MenuPage::Actions;
            for (const auto& item : tabs) {
                if (item.second == MenuPage::PackageSettings && !has_package_settings)
                    continue;
                if (item.second != MenuPage::Actions)
                    ImGui::SameLine();
                const bool selected_page = page_ == item.second;
                if (selected_page)
                    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(item.first))
                    page_ = item.second;
                if (selected_page)
                    ImGui::PopStyleColor();
            }
            ImGui::Separator();
            ImGui::BeginChild("page", {0, 0});
            if (page_ == MenuPage::Actions)
                Actions(host, snapshot, selected);
            else if (page_ == MenuPage::PackageSettings)
                PackageSettings(host, selected);
            else if (page_ == MenuPage::Controls)
                Controls(host, snapshot, selected);
#if HKSR_DEVELOPMENT
            else
                Diagnostics(host, snapshot, selected);
#endif
            ImGui::EndChild();
        }
        ImGui::EndChild();
        ImGui::EndDisabled();
    }
    ImGui::End();
    if (create_open_)
        Source(host, snapshot);
    if (layouts_open_)
        Layouts(host, snapshot);
    if (formations_open_)
        Formations(host, snapshot);
    if (task_inputs_)
        TaskInputs(host, snapshot);
    ImGui::PopStyleVar(4);
}
void Menu::PackageSettings(ApplicationService& host, const SceneCharacterStatus& selected) {
    auto draw_setting = [&](const PackageSettingState& s) {
        const auto label = s.label + "###pkg-setting-" + s.id;
        if (s.kind == PackageSettingKind::Toggle) {
            bool checked = std::get<bool>(s.value);
            if (ImGui::Checkbox(label.c_str(), &checked))
                Post(host, SetCharacterPackageSetting{selected.id, selected.creations, s.id, PackageSettingValue{checked}});
            if (!s.description.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", s.description.c_str());
        } else if (s.kind == PackageSettingKind::Slider) {
            float value = std::get<float>(s.value);
            const float def = std::get<float>(s.default_value);
            if (ImGui::SliderFloat(label.c_str(), &value, s.min_value, s.max_value, "%.1f"))
                Post(host, SetCharacterPackageSetting{selected.id, selected.creations, s.id, PackageSettingValue{value}});
            if (!s.description.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", s.description.c_str());
            ImGui::SameLine();
            char reset_buf[32];
            std::snprintf(reset_buf, sizeof(reset_buf), "%.0f", def);
            const auto reset_label = std::string(reset_buf) + "##reset-pkg-setting-" + s.id;
            if (ImGui::SmallButton(reset_label.c_str()))
                Post(host, SetCharacterPackageSetting{selected.id, selected.creations, s.id, PackageSettingValue{def}});
        } else {
            const auto& current_id = std::get<std::string>(s.value);
            const char* preview = current_id.c_str();
            for (const auto& opt : s.options) {
                if (opt.id == current_id) {
                    preview = opt.label.c_str();
                    break;
                }
            }
            if (ImGui::BeginCombo(label.c_str(), preview)) {
                for (const auto& opt : s.options) {
                    const bool is_selected = opt.id == current_id;
                    const auto opt_label = opt.label + "###pkg-opt-" + s.id + "-" + opt.id;
                    if (ImGui::Selectable(opt_label.c_str(), is_selected))
                        Post(host,
                             SetCharacterPackageSetting{selected.id, selected.creations, s.id, PackageSettingValue{opt.id}});
                    if (is_selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            if (!s.description.empty() && ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", s.description.c_str());
        }
        if (!s.description.empty()) {
            ImGui::PushTextWrapPos(0.f);
            ImGui::TextDisabled("%s", s.description.c_str());
            ImGui::PopTextWrapPos();
        }
    };

    bool had_ungrouped = false;
    std::vector<std::string> groups;
    for (const auto& s : selected.package_settings) {
        if (s.group.empty()) {
            draw_setting(s);
            had_ungrouped = true;
        } else if (std::find(groups.begin(), groups.end(), s.group) == groups.end()) {
            groups.push_back(s.group);
        }
    }
    if (had_ungrouped && !groups.empty())
        ImGui::Separator();
    for (const auto& group : groups) {
        const auto header = group + "###pkg-group-" + group;
        if (ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const auto& s : selected.package_settings) {
                if (s.group == group)
                    draw_setting(s);
            }
        }
    }
}
void Menu::Diagnostics(ApplicationService& host, const ApplicationSnapshot& snapshot,
                       const SceneCharacterStatus& selected) {
#if HKSR_DEVELOPMENT
    ImGui::Checkbox(L(UiText::TechnicalInputs), &show_technical_inputs_);
    Text(T(UiText::RawDiagnostics));
    if (!selected.look_support.Empty()) {
        std::string look_line;
        if (selected.look_support.kind == LookSupportKind::Existing)
            look_line = T(UiText::LookSupportExisting);
        else if (selected.look_support.kind == LookSupportKind::Prepared)
            look_line = T(UiText::LookSupportPrepared);
        else if (selected.look_support.kind == LookSupportKind::NotAuthored)
            look_line = T(UiText::LookSupportNotAuthored);
        else if (selected.look_support.kind == LookSupportKind::Pending)
            look_line = T(UiText::LookSupportPending);
        for (const auto& error : selected.look_support.errors)
            look_line += (look_line.empty() ? "" : "; ") + error;
        if (!selected.look_support.source.empty())
            look_line += (look_line.empty() ? "source=" : "; source=") + selected.look_support.source;
        Text(look_line);
    }
    Text(FormatCreationCount(language_, selected.creations, selected.retiring));
    for (const auto& error : snapshot.binding_errors)
        Text(error);
    Text(snapshot.controller_catalog_error);
    if (selected.session)
        for (const auto& error : selected.session->errors)
            Text(error);
    if (selected.handoff) {
        Text(selected.handoff->error);
        Text(selected.handoff->initialization_note);
        Text(selected.handoff->event_value_note);
    }
    if (selected.playback) {
        const auto& p = *selected.playback;
        Text(p.completion_note);
        Text(p.visual_note);
        Text(p.blink_note);
        Text(p.ready_note);
        Text(p.effect_note);
        if (p.last)
            Text(p.last->detail);
    }
    const auto* actions = snapshot.catalog ? snapshot.catalog->Actions(actor_) : nullptr;
    if (actions) {
        for (const auto& doc : actions->actions.documents) {
            ImGui::PushID(doc.input.source.path.c_str());
            Text(doc.input.source.path);
            for (const auto& issue : doc.issues)
                Text(issue.operation + ": " + issue.error);
            if (ImGui::SmallButton(L(UiText::ReloadDocument)))
                Post(host, RefreshActionDocument{doc.input.source});
            ImGui::PopID();
        }
        for (const auto& ability : actions->actions.abilities) {
            ImGui::PushID(ability.ability.c_str());
            Text(ability.ability);
            for (const auto& issue : ability.issues)
                Text(issue.error);
            if (ImGui::SmallButton(L(UiText::ReloadAbility)))
                Post(host, RefreshAbilitySource{ability.ability});
            ImGui::PopID();
        }
    }
#else
    (void)host;
    (void)snapshot;
    (void)selected;
#endif
}
}
