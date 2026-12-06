#include <hksr/framework/character/FollowController.hpp>
#include <algorithm>
#include <cmath>

namespace hksr::framework {
namespace {
constexpr float kDegToRad = 0.01745329252f;
constexpr float kRadToDeg = 57.295779513f;

float Dist3(api::Position3 a, api::Position3 b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float Dist2XZ(api::Position3 a, api::Position3 b) {
    const float dx = a.x - b.x;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

float WrapAngleDegrees(float deg) {
    while (deg > 180.f)
        deg -= 360.f;
    while (deg < -180.f)
        deg += 360.f;
    return deg;
}

api::Rotation4 YawToQuaternion(float yaw_deg) {
    const float half = yaw_deg * 0.5f * kDegToRad;
    return {0.f, std::sin(half), 0.f, std::cos(half)};
}

void ForwardAndRight(float yaw_deg, api::Position3& forward, api::Position3& right) {
    const float rad = yaw_deg * kDegToRad;
    const float s = std::sin(rad);
    const float c = std::cos(rad);
    forward = {s, 0.f, c};
    right = {c, 0.f, -s};
}

api::ExplorationGait SelectGait(float dist, const FollowDistances& d, bool was_moving, api::ExplorationGait prev) {
    const float walk_to_run_h = std::min(0.35f, std::max(0.f, (d.run_distance - d.walk_distance) * 0.25f));
    const float run_to_sprint_h = std::min(0.35f, std::max(0.f, (d.sprint_distance - d.run_distance) * 0.25f));

    if (!was_moving) {
        if (dist >= d.sprint_distance)
            return api::ExplorationGait::Sprint;
        if (dist >= d.run_distance)
            return api::ExplorationGait::Run;
        return api::ExplorationGait::Walk;
    }

    switch (prev) {
    case api::ExplorationGait::Sprint:
        if (dist < d.sprint_distance - run_to_sprint_h) {
            if (dist < d.run_distance - walk_to_run_h)
                return api::ExplorationGait::Walk;
            return api::ExplorationGait::Run;
        }
        return api::ExplorationGait::Sprint;
    case api::ExplorationGait::Run:
        if (dist >= d.sprint_distance)
            return api::ExplorationGait::Sprint;
        if (dist < d.run_distance - walk_to_run_h)
            return api::ExplorationGait::Walk;
        return api::ExplorationGait::Run;
    case api::ExplorationGait::Walk:
    case api::ExplorationGait::None:
        if (dist >= d.sprint_distance)
            return api::ExplorationGait::Sprint;
        if (dist >= d.run_distance)
            return api::ExplorationGait::Run;
        return api::ExplorationGait::Walk;
    }
    return api::ExplorationGait::Walk;
}

float ComputeSpeedRatio(float dist, const FollowDistances& d, api::ExplorationGait gait, bool in_formation,
                        float target_speed) {
    switch (gait) {
    case api::ExplorationGait::Walk: {
        const float span = std::max(0.5f, d.run_distance - d.stop_distance);
        const float t = std::clamp((dist - d.stop_distance) / span, 0.f, 1.f);
        if (in_formation && target_speed > 0.35f && dist < 1.2f)
            return 0.88f + 0.18f * std::clamp(dist / 1.2f, 0.f, 1.f);
        return 0.95f + 0.15f * t;
    }
    case api::ExplorationGait::Run: {
        const float span = std::max(0.5f, d.sprint_distance - d.run_distance);
        const float t = std::clamp((dist - d.run_distance) / span, 0.f, 1.f);
        return 1.0f + (in_formation ? 0.20f : 0.15f) * t;
    }
    case api::ExplorationGait::Sprint: {
        const float excess = std::max(0.f, dist - d.sprint_distance);
        return std::min(1.25f, 1.05f + excess * 0.03f);
    }
    case api::ExplorationGait::None:
        break;
    }
    return 1.f;
}

api::Position3 ResolveContractedSlotGoal(api::Position3 target_pos, float ref_yaw_deg, const FollowSlotOffset& slot,
                                         const std::function<std::optional<api::Position3>(api::Position3, float)>& sample) {
    api::Position3 fwd{}, right{};
    ForwardAndRight(ref_yaw_deg, fwd, right);
    auto make_point = [&](float scale) {
        return api::Position3{
            target_pos.x + (right.x * slot.lateral_x + fwd.x * slot.longitudinal_z) * scale,
            target_pos.y,
            target_pos.z + (right.z * slot.lateral_x + fwd.z * slot.longitudinal_z) * scale,
        };
    };

    const api::Position3 desired = make_point(1.0f);
    if (!sample)
        return desired;

    // Narrow-terrain fallback: if the ideal slot falls off NavMesh (e.g. beyond a wall or cliff),
    // contract toward the leader before falling back behind the leader.
    constexpr float kScales[] = {1.0f, 0.70f, 0.40f};
    for (float scale : kScales) {
        const api::Position3 candidate = make_point(scale);
        if (const auto snapped = sample(candidate, 1.0f)) {
            if (Dist2XZ(*snapped, candidate) <= 0.65f)
                return *snapped;
        }
    }
    const api::Position3 behind{target_pos.x - fwd.x * 1.2f, target_pos.y, target_pos.z - fwd.z * 1.2f};
    if (const auto snapped = sample(behind, 2.5f))
        return *snapped;
    if (const auto snapped = sample(desired, 2.5f))
        return *snapped;
    return desired;
}

api::Position3 ApplySoftPeerSeparation(api::Position3 goal, const std::vector<api::Position3>& peers,
                                       api::Position3 fallback_dir) {
    if (peers.empty())
        return goal;
    constexpr float kMinSpacing = 0.85f;
    constexpr float kMaxPush = 0.60f;
    float push_x = 0.f;
    float push_z = 0.f;
    for (const auto& peer : peers) {
        const float dx = goal.x - peer.x;
        const float dz = goal.z - peer.z;
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d < kMinSpacing) {
            const float overlap = kMinSpacing - d;
            if (d > 1e-3f) {
                push_x += (dx / d) * overlap;
                push_z += (dz / d) * overlap;
            } else {
                push_x += fallback_dir.x * overlap;
                push_z += fallback_dir.z * overlap;
            }
        }
    }
    const float mag = std::sqrt(push_x * push_x + push_z * push_z);
    if (mag > kMaxPush) {
        const float scale = kMaxPush / mag;
        push_x *= scale;
        push_z *= scale;
    }
    goal.x += push_x;
    goal.z += push_z;
    return goal;
}
} // namespace

void FollowController::Reset() {
    moving_ = false;
    pending_turn_ = false;
    current_gait_ = api::ExplorationGait::None;
    has_prev_target_ = false;
    prev_target_ = {};
    target_velocity_ = {};
    has_submitted_goal_ = false;
    last_submitted_goal_ = {};
    resubmit_elapsed_ = 0.f;
    retry_elapsed_ = 0.f;
}

FollowTickDecision FollowController::Tick(const FollowTickInput& in) {
    FollowTickDecision out;
    const float dt = (std::isfinite(in.dt) && in.dt > 0.f) ? std::min(in.dt, 0.25f) : 0.016f;
    resubmit_elapsed_ += dt;
    retry_elapsed_ += dt;

    // 1. Estimate target velocity (reset on large discontinuous teleport jumps).
    if (!has_prev_target_) {
        has_prev_target_ = true;
        prev_target_ = in.target_position;
        target_velocity_ = {};
    } else {
        const float jump = Dist3(in.target_position, prev_target_);
        if (jump > 6.0f) {
            target_velocity_ = {};
        } else {
            const float inv_dt = 1.f / std::max(dt, 1e-3f);
            const api::Position3 raw_vel{(in.target_position.x - prev_target_.x) * inv_dt, 0.f,
                                         (in.target_position.z - prev_target_.z) * inv_dt};
            const float alpha = std::clamp(dt / 0.15f, 0.05f, 0.6f);
            target_velocity_.x += (raw_vel.x - target_velocity_.x) * alpha;
            target_velocity_.y = 0.f;
            target_velocity_.z += (raw_vel.z - target_velocity_.z) * alpha;
        }
        prev_target_ = in.target_position;
    }

    const float ref_yaw = in.in_formation ? in.formation_heading_yaw_degrees : in.target_yaw_degrees;
    api::Position3 target_fwd{}, target_right{};
    ForwardAndRight(ref_yaw, target_fwd, target_right);

    // 2. Compute anchor goal (supports formation slots with narrow-terrain contraction and manual offsets).
    const bool has_manual_slot = std::abs(in.slot.lateral_x) > 1e-3f || std::abs(in.slot.longitudinal_z) > 1e-3f;
    const bool has_slot = in.in_formation || has_manual_slot;
    api::Position3 goal = in.target_position;
    if (has_slot) {
        goal = ResolveContractedSlotGoal(in.target_position, ref_yaw, in.slot, in.sample_navmesh);
    } else if (in.policy.avoid_target) {
        const float dx = in.self_position.x - in.target_position.x;
        const float dz = in.self_position.z - in.target_position.z;
        const float len = std::sqrt(dx * dx + dz * dz);
        const float ring = std::max(0.5f, in.distances.stop_distance * 0.85f);
        if (len > 0.15f) {
            goal.x += (dx / len) * ring;
            goal.z += (dz / len) * ring;
        } else {
            goal.x -= target_fwd.x * ring;
            goal.z -= target_fwd.z * ring;
        }
    }

    // Apply lightweight soft peer separation so followers do not stack on the exact same spot.
    if (!in.peer_positions.empty()) {
        goal = ApplySoftPeerSeparation(goal, in.peer_positions, target_right);
        if (in.sample_navmesh) {
            if (const auto snapped = in.sample_navmesh(goal, 1.5f))
                goal = *snapped;
        }
    }

    // 3. Teleport check when target is beyond teleport_distance.
    const float dist_to_target = Dist3(in.self_position, in.target_position);
    if (in.policy.allow_teleport && dist_to_target >= in.distances.teleport_distance) {
        const bool visible = in.policy.no_teleport_in_camera && in.in_camera && in.in_camera(in.self_position);
        if (!visible) {
            api::Position3 landing = goal;
            if (!has_slot) {
                const float offset = std::max(1.2f, in.distances.stop_distance);
                landing.x = in.target_position.x - target_fwd.x * offset;
                landing.y = in.target_position.y;
                landing.z = in.target_position.z - target_fwd.z * offset;
            }
            if (in.sample_navmesh) {
                if (const auto snapped = in.sample_navmesh(landing, 3.0f))
                    landing = *snapped;
            }
            float face_yaw = in.target_yaw_degrees;
            if (in.in_formation && in.formation_facing == FormationFacing::MatchHeading) {
                face_yaw = WrapAngleDegrees(ref_yaw + in.slot.yaw_offset_degrees);
            } else {
                const float face_dx = in.target_position.x - landing.x;
                const float face_dz = in.target_position.z - landing.z;
                if (face_dx * face_dx + face_dz * face_dz > 1e-4f)
                    face_yaw = std::atan2(face_dx, face_dz) * kRadToDeg;
            }
            moving_ = false;
            pending_turn_ = false;
            current_gait_ = api::ExplorationGait::None;
            has_submitted_goal_ = false;
            resubmit_elapsed_ = 0.f;
            retry_elapsed_ = 0.f;

            out.command = FollowCommandKind::Teleport;
            out.destination = landing;
            out.teleport_rotation = YawToQuaternion(face_yaw);
            out.gait = api::ExplorationGait::None;
            out.speed_ratio = 1.f;
            out.moving = false;
            return out;
        }
    }

    // Note: Do NOT gate SubmitMove on !in.on_navmesh. The native navigation
    // backend projects mild off-NavMesh starts back onto the mesh and walks back
    // smoothly without teleporting; SceneFollow escalates to local off-NavMesh
    // snap only if MoveTo rejects or stalls.

    // 4. Short lookahead prediction when target is actively moving.
    api::Position3 predicted_goal = goal;
    const float target_speed = std::sqrt(target_velocity_.x * target_velocity_.x + target_velocity_.z * target_velocity_.z);
    if (target_speed > 0.35f) {
        const float lookahead_dist = std::min(1.2f, target_speed * 0.18f);
        const float scale = lookahead_dist / target_speed;
        predicted_goal.x += target_velocity_.x * scale;
        predicted_goal.z += target_velocity_.z * scale;
    }

    const float dist_to_goal = Dist3(in.self_position, goal);
    const float start_threshold = has_slot
                                      ? std::clamp(in.distances.stop_distance * 0.35f, 0.55f, 0.90f)
                                      : std::max(in.distances.walk_distance, in.distances.stop_distance + 0.25f);
    const float stop_threshold = has_slot ? std::clamp(start_threshold * 0.48f, 0.25f, 0.42f) : in.distances.stop_distance;

    // 5. Stop / Start state transitions with hysteresis.
    if (moving_) {
        if (dist_to_goal <= stop_threshold) {
            moving_ = false;
            pending_turn_ = true;
            current_gait_ = api::ExplorationGait::None;
            has_submitted_goal_ = false;
            out.command = FollowCommandKind::Stop;
            out.gait = api::ExplorationGait::None;
            out.speed_ratio = 1.f;
            out.moving = false;
            return out;
        }
    } else {
        if (dist_to_goal > start_threshold) {
            moving_ = true;
            pending_turn_ = false;
        } else {
            // Arrived and stationary: turn in place once braking completes according to formation facing.
            if (pending_turn_ && !in.has_navigation && in.active_motion == api::ExplorationGait::None &&
                (in.nav_state == api::ExplorationNavState::Ready || in.nav_state == api::ExplorationNavState::Unknown)) {
                pending_turn_ = false;
                if (in.in_formation && in.formation_facing == FormationFacing::MatchHeading) {
                    const float desired_yaw = WrapAngleDegrees(ref_yaw + in.slot.yaw_offset_degrees);
                    const float yaw_diff = std::abs(WrapAngleDegrees(desired_yaw - in.self_yaw_degrees));
                    if (yaw_diff > 20.f) {
                        api::Position3 desired_fwd{}, unused_right{};
                        ForwardAndRight(desired_yaw, desired_fwd, unused_right);
                        out.command = FollowCommandKind::TurnInPlace;
                        out.turn_direction = desired_fwd;
                    }
                } else {
                    const float dx = in.target_position.x - in.self_position.x;
                    const float dz = in.target_position.z - in.self_position.z;
                    if (dx * dx + dz * dz > 0.09f) {
                        const float desired_yaw = std::atan2(dx, dz) * kRadToDeg;
                        const float yaw_diff = std::abs(WrapAngleDegrees(desired_yaw - in.self_yaw_degrees));
                        if (yaw_diff > 25.f) {
                            const float inv = 1.f / std::sqrt(dx * dx + dz * dz);
                            out.command = FollowCommandKind::TurnInPlace;
                            out.turn_direction = {dx * inv, 0.f, dz * inv};
                        }
                    }
                }
            }
            out.moving = false;
            out.gait = api::ExplorationGait::None;
            out.speed_ratio = 1.f;
            return out;
        }
    }

    // 6. Moving: pick gait, speed modulation, and decide whether to submit/update waypoint.
    const api::ExplorationGait prev_gait = current_gait_;
    const api::ExplorationGait next_gait = SelectGait(dist_to_goal, in.distances, prev_gait != api::ExplorationGait::None, prev_gait);
    current_gait_ = next_gait;
    out.gait = next_gait;
    out.speed_ratio = ComputeSpeedRatio(dist_to_goal, in.distances, next_gait, in.in_formation, target_speed);
    out.moving = true;

    api::Position3 nav_dest = predicted_goal;
    if (in.sample_navmesh) {
        if (const auto snapped = in.sample_navmesh(predicted_goal, 2.5f))
            nav_dest = *snapped;
    }

    const float goal_shift = has_submitted_goal_ ? Dist2XZ(nav_dest, last_submitted_goal_) : 999.f;
    const bool need_initial_submit = !has_submitted_goal_;
    const bool nav_dropped = !in.has_navigation && retry_elapsed_ >= 0.20f;
    const bool significant_shift = goal_shift >= 0.30f || (resubmit_elapsed_ >= 0.25f && goal_shift >= 0.12f);

    if (need_initial_submit || nav_dropped) {
        out.command = FollowCommandKind::SubmitMove;
        out.destination = nav_dest;
        out.update_existing = false;
        has_submitted_goal_ = true;
        last_submitted_goal_ = nav_dest;
        resubmit_elapsed_ = 0.f;
        retry_elapsed_ = 0.f;
    } else if (significant_shift) {
        out.command = FollowCommandKind::SubmitMove;
        out.destination = nav_dest;
        out.update_existing = true;
        last_submitted_goal_ = nav_dest;
        resubmit_elapsed_ = 0.f;
        retry_elapsed_ = 0.f;
    } else if (next_gait != prev_gait) {
        out.command = FollowCommandKind::UpdateGait;
    } else {
        out.command = FollowCommandKind::None;
    }
    return out;
}

} // namespace hksr::framework
