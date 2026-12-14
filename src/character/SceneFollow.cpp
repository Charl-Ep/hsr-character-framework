#include <hksr/framework/character/SceneCharacters.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hksr::framework {
namespace {
constexpr float kMaxBrakeWaitSeconds = 1.2f;

bool ExplorationWorld(const api::WorldFrame& frame) {
    return frame.battle.read.returned && !frame.battle.value && frame.disposing.read.returned &&
           !frame.disposing.value && !(frame.paused.read.returned && frame.paused.value);
}

const char* GaitName(api::ExplorationGait g) {
    switch (g) {
    case api::ExplorationGait::Walk:
        return "walk";
    case api::ExplorationGait::Run:
        return "run";
    case api::ExplorationGait::Sprint:
        return "sprint";
    case api::ExplorationGait::None:
        break;
    }
    return "idle";
}

float Dist3(api::Position3 a, api::Position3 b) {
    const float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float ClampFrameDt(const api::WorldFrame& frame) {
    return (std::isfinite(frame.delta_time) && frame.delta_time > 0.f) ? std::min(frame.delta_time, 0.25f) : 0.016f;
}

float YawFromQuaternion(api::Rotation4 q) {
    return std::atan2(2.f * (q.w * q.y + q.x * q.z), 1.f - 2.f * (q.y * q.y + q.x * q.x)) * 57.295779513f;
}

void ValidateFollowIntent(const FollowIntent& intent, std::uint64_t self_id) {
    if (intent.mode != FollowMode::Disabled && intent.mode != FollowMode::Player &&
        intent.mode != FollowMode::Instance)
        throw std::invalid_argument("unknown follow mode");
    if (intent.mode == FollowMode::Instance && intent.target == self_id)
        throw std::invalid_argument("cannot follow self");
    const auto& d = intent.distances;
    auto valid = [](float v) { return std::isfinite(v) && v >= 0.f; };
    if (!valid(d.stop_distance) || !valid(d.walk_distance) || !valid(d.run_distance) || !valid(d.sprint_distance) ||
        !valid(d.teleport_distance))
        throw std::invalid_argument("follow distances must be finite and nonnegative");
    if (d.stop_distance < 0.2f || d.walk_distance < d.stop_distance || d.run_distance < d.walk_distance ||
        d.sprint_distance < d.run_distance || d.teleport_distance < d.sprint_distance)
        throw std::invalid_argument("follow distances must be nondecreasing (stop <= walk <= run <= sprint <= teleport)");
    if (!std::isfinite(intent.slot_offset_x) || !std::isfinite(intent.slot_offset_z) ||
        std::abs(intent.slot_offset_x) > 12.f || std::abs(intent.slot_offset_z) > 12.f)
        throw std::invalid_argument("follow slot offset must be finite and within +/-12 m");
}
} // namespace

ActionRequest SceneCharacters::DefaultIdleAction(const Entry&) const {
    return FreeStyleState{"StandBy", 0.2f};
}

bool SceneCharacters::EnsureMovementStoppedForAction(Entry& entry, const api::WorldFrame* frame) {
    if (!entry.active || entry.active->revision != entry.revision)
        return true;
    auto& epoch = *entry.active;

    if (epoch.follow && epoch.follow->navigation) {
        auto& rt = *epoch.follow;
        const auto& st = rt.navigation->Status();
        const bool nav_busy =
            st.nav_state != api::ExplorationNavState::Ready && st.nav_state != api::ExplorationNavState::Unknown;
        const bool actively_moving = rt.braking_for_action || rt.controller.IsMoving() || st.has_navigation ||
                                     st.motion != api::ExplorationGait::None || nav_busy;
        if (actively_moving) {
            if (!rt.braking_for_action) {
                rt.braking_for_action = true;
                rt.brake_elapsed = 0.f;
                rt.controller.Reset();
                rt.navigation->Stop();
            }
            if (!frame)
                return false;
            const auto tel = rt.navigation->PollTelemetry(*frame);
            rt.brake_elapsed += ClampFrameDt(*frame);
            const bool after_idle = tel.nav_state == api::ExplorationNavState::Ready ||
                                    tel.nav_state == api::ExplorationNavState::Unknown;
            const bool settled = (!tel.has_navigation && after_idle && tel.motion == api::ExplorationGait::None) ||
                                 rt.brake_elapsed >= kMaxBrakeWaitSeconds;
            if (!settled)
                return false;
            rt.braking_for_action = false;
            rt.brake_elapsed = 0.f;
        }
    }

    if (epoch.follow) {
        epoch.follow->braking_for_action = false;
        epoch.follow->brake_elapsed = 0.f;
    }
    return true;
}

void SceneCharacters::SetFollow(std::uint64_t id, FollowIntent intent) {
    if (closing_)
        throw std::logic_error("scene registry closing");
    ValidateFollowIntent(intent, id);
    auto& entry = Edit(id);
    if (intent.mode != FollowMode::Disabled && !entry.status.capabilities.supports_follow)
        throw std::invalid_argument("follow is unavailable for this actor");
    if (intent.mode == FollowMode::Instance) {
        const auto target_it = entries_.find(intent.target);
        if (target_it == entries_.end() || target_it->second.status.deleting)
            throw std::invalid_argument("follow target instance does not exist");
        if (entry.plan.persistence == CharacterPersistence::Layout &&
            target_it->second.plan.persistence == CharacterPersistence::Session)
            throw std::invalid_argument("a saved character cannot retain a session-only follow target");
    }
    const bool target_changed = entry.follow.mode != intent.mode ||
                                (intent.mode == FollowMode::Instance && entry.follow.target != intent.target);
    entry.follow = intent;
    // Enabling Follow on an Exploration pose returns the actor to Default State
    // so native exploration navigation takes over immediately.
    if (intent.mode != FollowMode::Disabled && entry.action && entry.action->domain == ActionDomain::Exploration)
        ReturnToDefaultState(id);
    if (entry.active && entry.active->follow) {
        auto& rt = *entry.active->follow;
        rt.status.intent = intent;
        rt.status.effective_policy = intent.EffectivePolicy(global_follow_policy_);
        if (target_changed && intent.mode != FollowMode::Disabled) {
            rt.target_profile = {};
            rt.target_profile_entity = nullptr;
            rt.profile_retry_cooldown = 0.f;
            rt.controller.Reset();
            if (rt.navigation)
                rt.navigation->Stop();
        }
        if (intent.mode == FollowMode::Disabled) {
            rt.last_player_entity = nullptr;
            rt.last_player_pos.reset();
            rt.target_profile = {};
            rt.target_profile_entity = nullptr;
            rt.profile_retry_cooldown = 0.f;
            rt.controller.Reset();
            if (rt.navigation)
                rt.navigation->Stop();
            rt.status.phase = FollowPhase::Disabled;
            rt.status.gait = "idle";
            rt.status.error.clear();
            rt.status.notice.clear();
        }
    }
}

void SceneCharacters::SetGlobalFollowPolicy(FollowPolicy policy) {
    global_follow_policy_ = policy;
    for (auto& [id, entry] : entries_) {
        (void)id;
        if (entry.active && entry.active->follow)
            entry.active->follow->status.effective_policy = entry.follow.EffectivePolicy(global_follow_policy_);
    }
}

void SceneCharacters::SetFollowFormations(FollowFormationLibrary library) {
    auto normalized = NormalizeFollowFormationLibrary(std::move(library));
    const bool active_changed = normalized.active_formation_id != follow_formations_.active_formation_id;
    follow_formations_ = std::move(normalized);
    if (active_changed && follow_formations_.active_formation_id.empty())
        player_formation_tracker_.Reset();
}

void SceneCharacters::SetActiveFollowFormation(const std::string& id) {
    if (id.empty()) {
        follow_formations_.active_formation_id.clear();
        player_formation_tracker_.Reset();
        return;
    }
    if (!FindFollowFormation(follow_formations_, id))
        return;
    follow_formations_.active_formation_id = id;
}

void SceneCharacters::PrepareFollowFormationFrame(const api::WorldFrame& frame, const std::optional<SceneAddress>& scene,
                                                  std::optional<api::PlacementSnapshot>& player_cache,
                                                  std::optional<FormationFramePlan>& out_plan,
                                                  std::vector<std::pair<std::uint64_t, api::Position3>>& out_positions) {
    out_plan.reset();
    out_positions.clear();
    if (!ExplorationWorld(frame) || !scene || scene->key.empty()) {
        player_formation_tracker_.Reset();
        return;
    }

    std::vector<FormationMemberInput> player_members;
    for (const auto& [id, entry] : entries_) {
        if (entry.status.deleting || !entry.status.enabled || entry.status.scene != scene->key)
            continue;
        if (!entry.status.capabilities.supports_follow)
            continue;
        if (!entry.active || entry.active->world != frame.world || !entry.active->controls)
            continue;
        if (entry.follow.mode == FollowMode::Disabled)
            continue;
        const bool in_action_state =
            entry.action.has_value() || entry.intent_owner == Entry::IntentOwner::Task || entry.pending_task.has_value();
        const bool in_conversation = entry.active->interaction && entry.active->interaction->view.conversation;
        if (in_action_state || in_conversation)
            continue;

        const auto& control = entry.active->controls->Status();
        const auto pos = control.live.ready ? std::optional{control.live.position} : std::nullopt;
        if (pos)
            out_positions.emplace_back(id, *pos);

        const auto* handoff = entry.active->session->Handoff();
        if (entry.follow.mode == FollowMode::Player && handoff && handoff->Status().phase == HandoffPhase::Ready &&
            handoff->Status().ready_domain == ActionDomain::Exploration && !entry.return_to_default_pending &&
            !control.placement_pending && !(entry.active->follow && entry.active->follow->braking_for_action))
            player_members.push_back({id, pos});
    }

    const auto* active_formation = FindFollowFormation(follow_formations_, follow_formations_.active_formation_id);
    if (!active_formation || player_members.empty()) {
        player_formation_tracker_.Reset();
        return;
    }

    if (!player_cache && interaction_player_)
        player_cache = interaction_player_(frame);
    if (!player_cache || !player_cache->ready)
        return;

    const float dt = ClampFrameDt(frame);
    const float player_yaw = YawFromQuaternion(player_cache->rotation);
    out_plan = player_formation_tracker_.Update(dt, player_cache->position, player_yaw, *active_formation,
                                                player_members);
}

void SceneCharacters::ServiceFollow(Entry& entry, const api::WorldFrame& frame, bool ready,
                                    std::optional<api::PlacementSnapshot>& player_cache,
                                    const std::optional<FormationFramePlan>& formation_plan,
                                    const std::vector<std::pair<std::uint64_t, api::Position3>>& follower_positions) {
    auto& epoch = *entry.active;
    if (!epoch.follow)
        epoch.follow = std::make_unique<FollowRuntime>();
    auto& rt = *epoch.follow;
    const auto policy = entry.follow.EffectivePolicy(global_follow_policy_);

    rt.status.intent = entry.follow;
    rt.status.effective_policy = policy;
    rt.status.backend = FollowBackendKind::Exploration;
    rt.status.formation_id.clear();
    rt.status.assigned_slot = 0;
    const float dt = ClampFrameDt(frame);
    rt.off_mesh_snap_cooldown = std::max(0.f, rt.off_mesh_snap_cooldown - dt);
    rt.profile_retry_cooldown = std::max(0.f, rt.profile_retry_cooldown - dt);

    // While braking to transition into a queued Action/Task, EnsureMovementStoppedForAction owns locomotion.
    if (rt.braking_for_action) {
        rt.status.phase = FollowPhase::Paused;
        rt.status.notice = "paused:manual_action";
        return;
    }

    if (entry.follow.mode == FollowMode::Disabled) {
        if (rt.controller.IsMoving())
            rt.controller.Reset();
        if (rt.navigation && rt.navigation->Status().has_navigation)
            rt.navigation->Stop();
        rt.last_player_entity = nullptr;
        rt.last_player_pos.reset();
        rt.status.phase = FollowPhase::Disabled;
        rt.status.gait = "idle";
        rt.status.on_navmesh = true;
        rt.status.error.clear();
        return;
    }

    // Check keep_across_scene_teleport policy for Player target.
    api::GameEntity* player_entity = nullptr;
    if (entry.follow.mode == FollowMode::Player) {
        if (player_)
            player_entity = player_(frame);
        if (!player_cache && interaction_player_)
            player_cache = interaction_player_(frame);
        if (!policy.keep_across_scene_teleport) {
            const bool entity_switched =
                rt.last_player_entity && player_entity && player_entity != rt.last_player_entity;
            const bool player_teleported =
                rt.last_player_pos && player_cache && player_cache->ready &&
                Dist3(*rt.last_player_pos, player_cache->position) > 12.0f;
            if (entity_switched || player_teleported) {
                entry.follow.mode = FollowMode::Disabled;
                rt.controller.Reset();
                if (rt.navigation)
                    rt.navigation->Stop();
                rt.last_player_entity = nullptr;
                rt.last_player_pos.reset();
                rt.status.intent = entry.follow;
                rt.status.phase = FollowPhase::Disabled;
                rt.status.gait = "idle";
                rt.status.notice = "stopped_on_teleport_or_switch";
                rt.status.error.clear();
                return;
            }
        }
        if (player_entity)
            rt.last_player_entity = player_entity;
        if (player_cache && player_cache->ready)
            rt.last_player_pos = player_cache->position;
    }

    // Two-layer Default vs Action state machine:
    // Follow runs only in Default State (no active action or task) in Exploration domain.
    const auto* handoff = epoch.session->Handoff();
    const bool exploration_domain = handoff && handoff->Status().ready_domain == ActionDomain::Exploration;
    const bool in_action_state =
        entry.action.has_value() || entry.intent_owner == Entry::IntentOwner::Task || entry.pending_task.has_value();
    const bool in_conversation = epoch.interaction && epoch.interaction->view.conversation;
    const bool placing = epoch.controls && epoch.controls->Status().placement_pending;

    const char* pause_reason = nullptr;
    if (!ready || !ExplorationWorld(frame))
        pause_reason = "paused:non_exploration";
    else if (!exploration_domain)
        pause_reason = "paused:battle_domain";
    else if (in_conversation)
        pause_reason = "paused:conversation";
    else if (in_action_state)
        pause_reason = "paused:manual_action";

    if (pause_reason) {
        rt.controller.Reset();
        if (rt.navigation)
            rt.navigation->Stop();
        rt.status.phase = FollowPhase::Paused;
        rt.status.gait = "idle";
        rt.status.notice = pause_reason;
        return;
    }

    if (placing) {
        rt.controller.Reset();
        if (rt.navigation)
            rt.navigation->Stop();
        return;
    }

    // Single-track ExplorationNavigationSession for all exploration actors.
    if (!create_exploration_navigation_) {
        rt.status.phase = FollowPhase::Failed;
        rt.status.error = "exploration navigation service unavailable";
        return;
    }
    if (!rt.navigation) {
        const auto origin = VisualTarget(entry.status.id);
        if (!origin.token.entity || origin.world != frame.world) {
            rt.status.phase = FollowPhase::Waiting;
            return;
        }
        try {
            rt.navigation = create_exploration_navigation_(origin.token, frame.world);
        } catch (const std::exception& e) {
            rt.status.phase = FollowPhase::Failed;
            rt.status.error = e.what();
            return;
        }
    }

    if (!rt.navigation->EnsureReady(frame)) {
        const auto& st = rt.navigation->Status();
        rt.status.error = st.error;
        rt.status.phase = st.error.empty() ? FollowPhase::Waiting : FollowPhase::Failed;
        rt.status.gait = "idle";
        return;
    }

    // Resolve target entity and read its world pose.
    api::GameEntity* target_entity = nullptr;
    if (entry.follow.mode == FollowMode::Player) {
        target_entity = player_entity;
    } else if (entry.follow.mode == FollowMode::Instance) {
        if (const auto* other = Active(entry.follow.target, frame))
            target_entity = other->Character().Creation().factory.entity;
    }
    api::ExplorationEntityPose target_pose{};
    if (target_entity)
        target_pose = rt.navigation->ReadTargetPose(frame, target_entity);
    if (!target_pose.valid && entry.follow.mode == FollowMode::Player && player_cache && player_cache->ready) {
        target_pose.valid = true;
        target_pose.position = player_cache->position;
        target_pose.yaw_degrees = YawFromQuaternion(player_cache->rotation);
    }
    if (!target_pose.valid) {
        rt.controller.Reset();
        rt.navigation->Stop();
        rt.status.phase = FollowPhase::TargetUnavailable;
        rt.status.gait = "idle";
        return;
    }

    const auto telemetry = rt.navigation->PollTelemetry(frame);
    const auto& nav_status = rt.navigation->Status();
    rt.status.attached_navigation = nav_status.attached_navigation;
    rt.status.on_navmesh = telemetry.on_navmesh;
    rt.status.notice.clear();

    if (!telemetry.pose_valid) {
        rt.status.phase = FollowPhase::Waiting;
        rt.status.gait = "idle";
        return;
    }

    if (target_entity != rt.target_profile_entity) {
        rt.target_profile_entity = target_entity;
        rt.target_profile = {};
        rt.profile_retry_cooldown = 0.f;
    }
    if ((!rt.self_profile.valid || (target_entity && !rt.target_profile.valid)) && rt.profile_retry_cooldown <= 0.f) {
        if (!rt.self_profile.valid)
            rt.self_profile = rt.navigation->ReadMovementProfile(frame);
        if (target_entity && !rt.target_profile.valid)
            rt.target_profile = rt.navigation->ReadMovementProfile(frame, target_entity);
        if (!rt.self_profile.valid || (target_entity && !rt.target_profile.valid))
            rt.profile_retry_cooldown = 1.0f;
    }

    FollowTickInput tick;
    tick.dt = dt;
    tick.distances = entry.follow.distances;
    tick.policy = policy;
    tick.self_position = telemetry.position;
    tick.self_yaw_degrees = telemetry.yaw_degrees;
    tick.target_position = target_pose.position;
    tick.target_yaw_degrees = target_pose.yaw_degrees;
    tick.has_navigation = telemetry.has_navigation;
    tick.on_navmesh = telemetry.on_navmesh;
    tick.in_standby_anim_zone = telemetry.in_standby_anim_zone;
    tick.active_motion = telemetry.motion;
    tick.nav_state = telemetry.nav_state;
    tick.self_profile = rt.self_profile;
    tick.target_profile = rt.target_profile;

    if (entry.follow.mode == FollowMode::Player && formation_plan) {
        const auto idx_it = formation_plan->assigned_slots.find(entry.status.id);
        if (idx_it != formation_plan->assigned_slots.end()) {
            const auto& slot = formation_plan->slots[idx_it->second];
            tick.in_formation = true;
            tick.formation_heading_yaw_degrees = formation_plan->reference_yaw_degrees;
            tick.formation_facing = formation_plan->facing;
            tick.slot = {slot.lateral_x, slot.longitudinal_z, slot.yaw_offset_degrees};
            rt.status.formation_id = formation_plan->formation_id;
            rt.status.assigned_slot = static_cast<int>(idx_it->second) + 1;
        }
    } else if (std::abs(entry.follow.slot_offset_x) > 1e-3f || std::abs(entry.follow.slot_offset_z) > 1e-3f) {
        tick.slot = {entry.follow.slot_offset_x, entry.follow.slot_offset_z, 0.f};
    }

    for (const auto& [other_id, other_pos] : follower_positions) {
        if (other_id != entry.status.id)
            tick.peer_positions.push_back(other_pos);
    }

    tick.sample_navmesh = [&](api::Position3 pt, float max_dist) {
        if (auto s = rt.navigation->SampleNavMesh(frame, pt, max_dist))
            return s;
        return interaction_sample_ ? interaction_sample_(pt, max_dist) : std::optional<api::Position3>{};
    };
    if (interaction_project_)
        tick.in_camera = [&](api::Position3 pt) { return interaction_project_(pt).has_value(); };

    const auto decision = rt.controller.Tick(tick);

    // Repositioning (catch-up teleport and off-NavMesh snap) goes through the
    // synchronized placement boundary (CharacterControls::Place) so the
    // movement thread does not overwrite the actor back to the old coordinate.
    if (decision.command == FollowCommandKind::Teleport) {
        rt.navigation->Stop();
        rt.controller.Reset();
        rt.off_mesh_stuck_seconds = 0.f;
        if (epoch.controls)
            epoch.controls->Place(decision.destination, decision.teleport_rotation, false, true);
        rt.status.error = rt.navigation->Status().error;
        rt.status.gait = "idle";
        rt.status.phase = rt.status.error.empty() ? FollowPhase::Following : FollowPhase::Failed;
        return;
    }

    auto try_off_mesh_snap = [&] {
        rt.status.phase = FollowPhase::OffNavMesh;
        rt.status.gait = GaitName(telemetry.motion);
        rt.status.error.clear();
        if (policy.auto_snap_off_navmesh && rt.off_mesh_snap_cooldown <= 0.f && epoch.controls) {
            std::optional<api::Position3> snapped = rt.navigation->SampleNavMesh(frame, telemetry.position, 10.f);
            if (!snapped && interaction_sample_)
                snapped = interaction_sample_(telemetry.position, 10.f);
            if (snapped) {
                const float half = telemetry.yaw_degrees * 0.00872664626f;
                const api::Rotation4 rot{0.f, std::sin(half), 0.f, std::cos(half)};
                rt.navigation->Stop();
                rt.controller.Reset();
                rt.off_mesh_stuck_seconds = 0.f;
                epoch.controls->Place(*snapped, rot, false, true);
                rt.off_mesh_snap_cooldown = 1.5f;
            }
        }
    };

    rt.navigation->SetSpeedRatio(decision.speed_ratio);

    bool move_rejected = false;
    switch (decision.command) {
    case FollowCommandKind::SubmitMove:
        move_rejected = !rt.navigation->MoveTo(frame, decision.destination, decision.gait, decision.update_existing);
        break;
    case FollowCommandKind::UpdateGait:
        rt.navigation->UpdateGait(frame, decision.gait);
        break;
    case FollowCommandKind::Stop:
        rt.navigation->Stop();
        break;
    case FollowCommandKind::Teleport:
        break;
    case FollowCommandKind::TurnInPlace:
        rt.navigation->TurnInPlace(decision.turn_direction);
        break;
    case FollowCommandKind::None:
        break;
    }

    if (telemetry.on_navmesh || telemetry.motion != api::ExplorationGait::None) {
        rt.off_mesh_stuck_seconds = 0.f;
    } else if (decision.moving && !telemetry.has_navigation) {
        rt.off_mesh_stuck_seconds += dt;
    }

    // Only escalate to OffNavMesh local snap when navigation actually rejects
    // the off-NavMesh start or stalls with zero motion.
    if (!telemetry.on_navmesh && (move_rejected || rt.off_mesh_stuck_seconds >= 0.6f)) {
        rt.controller.Reset();
        try_off_mesh_snap();
        return;
    }

    const auto& after = rt.navigation->Status();
    rt.status.error = after.error;
    rt.status.gait = GaitName(decision.moving ? decision.gait : telemetry.motion);
    if (!after.error.empty())
        rt.status.phase = FollowPhase::Failed;
    else
        rt.status.phase = FollowPhase::Following;
}
} // namespace hksr::framework
