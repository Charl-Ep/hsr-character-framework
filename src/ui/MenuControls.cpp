#include "Menu.hpp"
#include "MenuLabels.hpp"
#include "Widgets.hpp"
#include "ControlMessages.hpp"
#include <cmath>

namespace hksr::framework::ui {
void Menu::Controls(ApplicationService& host, const ApplicationSnapshot& snapshot,
                    const SceneCharacterStatus& selected) {
    const auto same_look = [](const LookIntent& a, const LookIntent& b) {
        return a.mode == b.mode && a.target == b.target && a.point.x == b.point.x && a.point.y == b.point.y &&
               a.point.z == b.point.z && a.max_distance == b.max_distance;
    };
    if (look_pending_ && same_look(*look_pending_, selected.look))
        look_pending_.reset();
    if (follow_pending_ && *follow_pending_ == selected.follow.intent)
        follow_pending_.reset();
    const bool changed_actor = edited_actor_ != actor_;
    if (edited_actor_ != actor_) {
        edited_actor_ = actor_;
        pose_dirty_ = false;
        look_pending_.reset();
        follow_pending_.reset();
    }
    if (changed_actor || (!follow_pending_ && !ImGui::IsAnyItemActive()))
        follow_draft_ = selected.follow.intent;
    if (changed_actor || (!look_pending_ && !ImGui::IsAnyItemActive())) {
        const auto& look = selected.look;
        look_mode_ = look.mode == LookMode::Automatic  ? 0
                     : look.mode == LookMode::Disabled ? 1
                     : look.mode == LookMode::Point    ? 3
                                                       : 2;
        look_target_ = look.mode == LookMode::Player ? 0 : look.target;
        look_point_[0] = look.point.x;
        look_point_[1] = look.point.y;
        look_point_[2] = look.point.z;
        look_limit_ = look.max_distance > 0;
        if (look_limit_)
            look_distance_ = look.max_distance;
    }
    const auto pose = selected.controls && selected.controls->live.ready
                          ? CharacterPlacement{selected.controls->live.position, selected.controls->live.rotation}
                          : selected.placement;
    if (!pose_dirty_ && (!selected.controls || !selected.controls->placement_pending)) {
        edit_position_[0] = pose.position.x;
        edit_position_[1] = pose.position.y;
        edit_position_[2] = pose.position.z;
        const auto q = pose.rotation;
        edit_yaw_ = std::atan2(2 * (q.w * q.y + q.x * q.z), 1 - 2 * (q.y * q.y + q.x * q.x)) * 57.295779513f;
    }
    auto rotation = [](float degrees) {
        const auto half = degrees * 0.00872664626f;
        return api::Rotation4{0, std::sin(half), 0, std::cos(half)};
    };
    if (ImGui::CollapsingHeader(L(UiText::PositionHeading), ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::BeginDisabled(!selected.active || !selected.controls);
        pose_dirty_ |= ImGui::InputFloat3(L(UiText::WorldPosition), edit_position_);
        pose_dirty_ |= ImGui::InputFloat(L(UiText::YawDegrees), &edit_yaw_);
        if (ImGui::Button(L(UiText::ApplyPlacement))) {
            Post(host, PlaceCharacter{
                actor_, {{edit_position_[0], edit_position_[1], edit_position_[2]}, rotation(edit_yaw_)}, false});
            pose_dirty_ = false;
        }
        ImGui::SameLine();
        if (ImGui::Button(L(UiText::ReadPosition)))
            pose_dirty_ = false;
        ImGui::InputFloat(L(UiText::MoveStep), &move_step_, 0.01f, 0.1f, "%.3f");
        ImGui::InputFloat(L(UiText::TurnStep), &turn_step_, 1.0f, 15.0f, "%.1f");
        DrawPlacementSteps(
            move_step_, turn_step_,
            [&](int axis, float amount) {
                CharacterPlacement delta;
                delta.rotation = {0, 0, 0, 1};
                if (axis == 0)
                    delta.position.x = amount;
                else if (axis == 1) {
                    delta.position.y = amount;
                    delta.snap_to_ground = false;
                } else if (axis == 2)
                    delta.position.z = amount;
                else if (axis == 4)
                    delta.snap_to_ground = true;
                else
                    delta.rotation = rotation(amount);
                Post(host, PlaceCharacter{actor_, delta, true});
                pose_dirty_ = false;
            },
            language_);
        ImGui::EndDisabled();
        if (selected.package.source == SourceKind::Official &&
            selected.package.construction == ConstructionKind::MapNpc)
            Text(T(UiText::NpcPlacementHint));
        if (selected.controls)
            Text(selected.controls->live.error);
    }
    if (selected.capabilities.supports_gaze &&
        ImGui::CollapsingHeader(L(UiText::GazeHeading), ImGuiTreeNodeFlags_DefaultOpen)) {
        bool changed = false;
        const UiText modes[] = {UiText::Automatic, UiText::Disabled, UiText::LookEntity, UiText::LookPoint};
        if (BeginChoices(L(UiText::LookMode), T(modes[look_mode_]))) {
            for (int i = 0; i < 4; ++i)
                if (ImGui::Selectable(L(modes[i]), look_mode_ == i)) {
                    look_mode_ = i;
                    changed = true;
                }
            ImGui::EndCombo();
        }
        const auto* rows = snapshot.catalog && snapshot.catalog->rows ? snapshot.catalog->rows.get() : nullptr;
        std::string target_label = look_target_ ? T(UiText::SelectInstance) : T(UiText::PlayerTarget);
        for (const auto& row : snapshot.characters)
            if (row.id == look_target_ && !row.deleting)
                target_label = ActorName(row.package, rows, language_, row.skin_id,
                                         snapshot.catalog ? snapshot.catalog->skins.get() : nullptr);
        if (look_mode_ == 2 && BeginChoices(L(UiText::LookTarget), target_label.c_str())) {
            if (ImGui::Selectable(L(UiText::PlayerTarget), look_target_ == 0)) {
                look_target_ = 0;
                changed = true;
            }
            for (const auto& row : snapshot.characters)
                if (row.id != actor_ && !row.deleting && row.scene == selected.scene) {
                    const auto label = ActorName(row.package, rows, language_, row.skin_id,
                                                 snapshot.catalog ? snapshot.catalog->skins.get() : nullptr) +
                                       "###look-" + std::to_string(row.id);
                    if (ImGui::Selectable(label.c_str(), row.id == look_target_)) {
                        look_target_ = row.id;
                        changed = true;
                    }
                }
            ImGui::EndCombo();
        }
        if (look_mode_ == 3)
            changed |= ImGui::InputFloat3(L(UiText::GazePosition), look_point_);
        if (look_mode_ >= 2) {
            changed |= ImGui::Checkbox(L(UiText::GazeDistanceLimit), &look_limit_);
            if (look_limit_ && ImGui::InputFloat(L(UiText::GazeMaxDistance), &look_distance_, 0.5f, 5, "%.1f")) {
                if (std::isfinite(look_distance_))
                    look_distance_ = std::max(0.1f, look_distance_);
                changed = true;
            }
        }
        if (changed && std::isfinite(look_distance_) && std::isfinite(look_point_[0]) &&
            std::isfinite(look_point_[1]) && std::isfinite(look_point_[2])) {
            LookIntent intent;
            intent.mode = look_mode_ == 0   ? LookMode::Automatic
                          : look_mode_ == 1 ? LookMode::Disabled
                          : look_mode_ == 3 ? LookMode::Point
                          : look_target_    ? LookMode::Instance
                                            : LookMode::Player;
            intent.target = look_target_;
            intent.point = {look_point_[0], look_point_[1], look_point_[2]};
            intent.max_distance = look_limit_ ? look_distance_ : 0;
            look_pending_ = intent;
            look_serial_ = Post(host, LookCharacter{actor_, intent});
        }
        if (selected.controls)
            Text(GazeStatusText(*selected.controls, language_));
    }
    if (selected.capabilities.supports_follow &&
        ImGui::CollapsingHeader(L(UiText::FollowHeading), ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto* rows = snapshot.catalog && snapshot.catalog->rows ? snapshot.catalog->rows.get() : nullptr;
        bool follow_changed = false;

        const UiText follow_modes[] = {UiText::Disabled, UiText::FollowPlayer, UiText::FollowInstance};
        int fmode = follow_draft_.mode == FollowMode::Disabled ? 0
                    : follow_draft_.mode == FollowMode::Player ? 1
                                                               : 2;
        if (BeginChoices(L(UiText::FollowMode), T(follow_modes[fmode]))) {
            for (int i = 0; i < 3; ++i) {
                if (ImGui::Selectable(L(follow_modes[i]), fmode == i)) {
                    fmode = i;
                    follow_draft_.mode = i == 0 ? FollowMode::Disabled
                                         : i == 1 ? FollowMode::Player
                                                  : FollowMode::Instance;
                    if (follow_draft_.mode == FollowMode::Instance && !follow_draft_.target) {
                        for (const auto& row : snapshot.characters)
                            if (row.id != actor_ && !row.deleting && row.scene == selected.scene) {
                                follow_draft_.target = row.id;
                                break;
                            }
                    }
                    follow_changed = true;
                }
            }
            ImGui::EndCombo();
        }

        if (follow_draft_.mode == FollowMode::Player) {
            std::string active_name = T(UiText::FormationFree);
            const auto* active_fmt =
                FindFollowFormation(snapshot.follow_formations, snapshot.follow_formations.active_formation_id);
            if (active_fmt) {
                if (active_fmt->id == "column")
                    active_name = T(UiText::FormationPresetColumn);
                else if (active_fmt->id == "row")
                    active_name = T(UiText::FormationPresetRow);
                else if (active_fmt->id == "triangle")
                    active_name = T(UiText::FormationPresetTriangle);
                else if (active_fmt->id == "escort")
                    active_name = T(UiText::FormationPresetEscort);
                else
                    active_name = active_fmt->name;
            }
            ImGui::Text("%s: %s", T(UiText::FormationActiveLabel), active_name.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(L(UiText::FormationOpenEditor)))
                formations_open_ = true;
        }

        if (follow_draft_.mode == FollowMode::Instance ||
            (follow_draft_.mode == FollowMode::Player && snapshot.follow_formations.active_formation_id.empty())) {
            if (ImGui::TreeNode(L(UiText::FollowCustomOffset))) {
                if (ImGui::SliderFloat(L(UiText::FormationSlotX), &follow_draft_.slot_offset_x, -6.f, 6.f, "%.2f m"))
                    follow_changed = true;
                if (ImGui::SliderFloat(L(UiText::FormationSlotZ), &follow_draft_.slot_offset_z, -6.f, 6.f, "%.2f m"))
                    follow_changed = true;
                ImGui::TreePop();
            }
        }

        if (follow_draft_.mode == FollowMode::Instance) {
            std::string ftarget_label = T(UiText::SelectInstance);
            for (const auto& row : snapshot.characters)
                if (row.id == follow_draft_.target && !row.deleting)
                    ftarget_label = ActorName(row.package, rows, language_, row.skin_id,
                                              snapshot.catalog ? snapshot.catalog->skins.get() : nullptr);
            if (BeginChoices(L(UiText::FollowTarget), ftarget_label.c_str())) {
                for (const auto& row : snapshot.characters)
                    if (row.id != actor_ && !row.deleting && row.scene == selected.scene) {
                        const auto label = ActorName(row.package, rows, language_, row.skin_id,
                                                     snapshot.catalog ? snapshot.catalog->skins.get() : nullptr) +
                                           "###follow-" + std::to_string(row.id);
                        if (ImGui::Selectable(label.c_str(), row.id == follow_draft_.target)) {
                            follow_draft_.target = row.id;
                            follow_changed = true;
                        }
                    }
                ImGui::EndCombo();
            }
        }

        auto draw_policy_switches = [&](FollowPolicy& p, const char* id_suffix) {
            bool changed = false;
            auto box = [&](UiText text, bool& val) {
                std::string lbl = std::string(T(text)) + "###" + id_suffix + std::to_string(static_cast<int>(text));
                changed |= ImGui::Checkbox(lbl.c_str(), &val);
            };
            box(UiText::FollowAllowTeleport, p.allow_teleport);
            box(UiText::FollowNoTeleportInCamera, p.no_teleport_in_camera);
            box(UiText::FollowKeepAcrossTeleport, p.keep_across_scene_teleport);
            box(UiText::FollowAutoSnapOffNavMesh, p.auto_snap_off_navmesh);
            box(UiText::FollowAvoidTarget, p.avoid_target);
            return changed;
        };

        if (ImGui::Checkbox(L(UiText::FollowUseGlobalPolicy), &follow_draft_.use_global_policy)) {
            if (!follow_draft_.use_global_policy)
                follow_draft_.policy_override = snapshot.global_follow_policy;
            follow_changed = true;
        }

        if (follow_draft_.use_global_policy) {
            if (ImGui::TreeNode(L(UiText::FollowGlobalPolicyHeading))) {
                auto global_policy = snapshot.global_follow_policy;
                if (draw_policy_switches(global_policy, "global-follow-"))
                    Post(host, SetGlobalFollowPolicy{global_policy});
                ImGui::TreePop();
            }
        } else {
            if (ImGui::TreeNodeEx(L(UiText::FollowActorPolicyHeading), ImGuiTreeNodeFlags_DefaultOpen)) {
                follow_changed |= draw_policy_switches(follow_draft_.policy_override, "actor-follow-");
                ImGui::TreePop();
            }
        }

        if (ImGui::TreeNode(L(UiText::FollowDistancesHeading))) {
            auto& d = follow_draft_.distances;
            auto slider = [&](UiText text, float& val, float min_v, float max_v) {
                if (ImGui::SliderFloat(L(text), &val, min_v, max_v, "%.1f m")) {
                    follow_changed = true;
                }
            };
            slider(UiText::FollowStopDistance, d.stop_distance, 0.5f, 8.0f);
            slider(UiText::FollowWalkDistance, d.walk_distance, d.stop_distance, 12.0f);
            slider(UiText::FollowRunDistance, d.run_distance, d.walk_distance, 18.0f);
            slider(UiText::FollowSprintDistance, d.sprint_distance, d.run_distance, 25.0f);
            slider(UiText::FollowTeleportDistance, d.teleport_distance, d.sprint_distance + 1.0f, 50.0f);
            d.walk_distance = std::max(d.walk_distance, d.stop_distance);
            d.run_distance = std::max(d.run_distance, d.walk_distance);
            d.sprint_distance = std::max(d.sprint_distance, d.run_distance);
            d.teleport_distance = std::max(d.teleport_distance, d.sprint_distance);
            ImGui::TreePop();
        }

        if (follow_changed && (follow_draft_.mode != FollowMode::Instance || follow_draft_.target != 0)) {
            follow_pending_ = follow_draft_;
            Post(host, FollowCharacter{actor_, follow_draft_});
        }

        const auto& fs = selected.follow;
        if (fs.backend == FollowBackendKind::Exploration) {
            if (!fs.formation_id.empty() && fs.assigned_slot > 0) {
                std::string line = std::string(T(UiText::FollowBackendExploration)) + " | #" +
                                   std::to_string(fs.assigned_slot);
                Text(line);
            } else {
                Text(T(UiText::FollowBackendExploration));
            }
        }

        if (fs.notice == "stopped_on_teleport_or_switch")
            Text(T(UiText::FollowStoppedOnTeleportNotice));

        if (fs.phase == FollowPhase::OffNavMesh)
            Text(T(UiText::FollowOffNavMeshNotice));
        else if (fs.phase == FollowPhase::Paused) {
            if (fs.notice == "paused:battle_domain") {
                Text(T(UiText::FollowPausedBattleNotice));
                if (ImGui::Button(L(UiText::ReturnToDefaultState)))
                    Post(host, ReturnToDefaultState{actor_});
            } else if (fs.notice == "paused:manual_action") {
                Text(T(UiText::FollowPausedManualActionNotice));
                if (ImGui::Button(L(UiText::ReturnToDefaultState)))
                    Post(host, ReturnToDefaultState{actor_});
            } else if (fs.notice == "paused:conversation")
                Text(T(UiText::FollowPausedConversationNotice));
            else
                Text(T(UiText::FollowPausedNotice));
        } else if (fs.phase == FollowPhase::TargetUnavailable)
            Text(T(UiText::FollowTargetUnavailableNotice));
        if (!fs.error.empty())
            Text(fs.error);
    }
}
}
