#include <hksr/framework/character/FollowController.hpp>
#include <algorithm>
#include <cmath>

namespace hksr::framework {
namespace {
constexpr float kDegToRad = 0.01745329252f;
constexpr float kRadToDeg = 57.295779513f;

// Gait policy constants
constexpr float kSprintToRunDelaySeconds = 0.25f;
constexpr float kRunToWalkDelaySeconds = 0.25f;
constexpr float kTargetWalkMinSpeed = 0.35f;
constexpr float kTargetWalkMaxSpeed = 2.60f;
constexpr float kTargetStoppedRawSpeed = 0.25f;
constexpr float kTargetDecelHoldSeconds = 0.12f;
constexpr float kHoldSprintOnStopMargin = 1.00f;

// Braking lead & target coast calibration (driven by per-body ExplorationMovementProfile)
constexpr float kBakedStopCoastFactor = 0.92f;
constexpr float kTargetCoastCreditFactor = 0.80f;

// Post-stop guard, anti-bounce hysteresis, and StandBy turn gate
constexpr float kBrakingSettleSpeed = 0.20f;
constexpr float kBrakingTargetMoveCancel = 0.65f;
constexpr float kBrakingFarDistanceCancel = 1.50f;
constexpr float kAntiBounceBufferMeters = 0.40f;
constexpr float kAntiBounceDurationSeconds = 1.80f;
constexpr float kTurnStandbyFallbackSeconds = 1.80f;

int GaitRank(api::ExplorationGait gait) {
    switch (gait) {
    case api::ExplorationGait::None:
        return 0;
    case api::ExplorationGait::Walk:
        return 1;
    case api::ExplorationGait::Run:
        return 2;
    case api::ExplorationGait::Sprint:
        return 3;
    }
    return 0;
}

float EstimateStopCoastMeters(float closing_speed, api::ExplorationGait gait,
                              const api::ExplorationMovementProfile& profile) {
    if (closing_speed <= 0.3f)
        return 0.f;
    const float walk_speed = std::max(0.5f, profile.walk_speed);
    const float run_speed = std::max(walk_speed + 0.5f, profile.run_speed);
    const float sprint_speed = std::max(run_speed + 0.5f, profile.sprint_speed);
    const float walk_stop = std::max(0.05f, profile.walk_stop_distance) * kBakedStopCoastFactor;
    const float run_stop = std::max(walk_stop, profile.run_stop_distance * kBakedStopCoastFactor);
    const float sprint_stop = std::max(run_stop, profile.sprint_stop_distance * kBakedStopCoastFactor);

    switch (gait) {
    case api::ExplorationGait::Walk: {
        const float ratio = std::clamp(closing_speed / walk_speed, 0.25f, 1.35f);
        return walk_stop * ratio;
    }
    case api::ExplorationGait::Run: {
        // If we just stepped down from Sprint while still carrying sprint velocity,
        // interpolate into Sprint stop coast so residual momentum never causes overshoot.
        if (closing_speed > run_speed * 1.15f) {
            const float u = std::clamp((closing_speed - run_speed) / (sprint_speed - run_speed), 0.f, 1.25f);
            return run_stop + (sprint_stop - run_stop) * u;
        }
        const float ratio = std::clamp(closing_speed / run_speed, 0.25f, 1.25f);
        return run_stop * ratio;
    }
    case api::ExplorationGait::Sprint: {
        const float ratio = std::clamp(closing_speed / sprint_speed, 0.25f, 1.30f);
        return sprint_stop * ratio;
    }
    case api::ExplorationGait::None:
        return 0.f;
    }
    return 0.f;
}

float EstimateTargetRemainingCoastMeters(float target_along_speed, const api::ExplorationMovementProfile& profile) {
    if (target_along_speed <= 0.3f)
        return 0.f;
    const float w_spd = std::max(0.5f, profile.walk_speed);
    const float r_spd = std::max(w_spd + 0.5f, profile.run_speed);
    const float s_spd = std::max(r_spd + 0.5f, profile.sprint_speed);
    const float w_stop = std::max(0.05f, profile.walk_stop_distance) * kBakedStopCoastFactor;
    const float r_stop = std::max(w_stop, profile.run_stop_distance * kBakedStopCoastFactor);
    const float s_stop = std::max(r_stop, profile.sprint_stop_distance * kBakedStopCoastFactor);

    const float v = target_along_speed;
    const float v2 = v * v;
    if (v <= w_spd) {
        const float frac = v / w_spd;
        return w_stop * frac * frac;
    }
    if (v <= r_spd) {
        const float t = (v2 - w_spd * w_spd) / std::max(1e-3f, r_spd * r_spd - w_spd * w_spd);
        return w_stop + (r_stop - w_stop) * t;
    }
    const float t = std::clamp((v2 - r_spd * r_spd) / std::max(1e-3f, s_spd * s_spd - r_spd * r_spd), 0.f, 1.35f);
    return r_stop + (s_stop - r_stop) * t;
}

float MinBrakingGuardSeconds(api::ExplorationGait gait) {
    switch (gait) {
    case api::ExplorationGait::Walk:
        return 0.18f;
    case api::ExplorationGait::Run:
        return 0.26f;
    case api::ExplorationGait::Sprint:
        return 0.38f;
    case api::ExplorationGait::None:
        break;
    }
    return 0.f;
}

float MaxBrakingGuardSeconds(api::ExplorationGait gait) {
    switch (gait) {
    case api::ExplorationGait::Walk:
        return 0.65f;
    case api::ExplorationGait::Run:
        return 0.95f;
    case api::ExplorationGait::Sprint:
        return 1.50f;
    case api::ExplorationGait::None:
        break;
    }
    return 0.80f;
}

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

api::ExplorationGait SelectRawGait(float dist, const FollowDistances& d, bool was_moving, api::ExplorationGait prev) {
    const float walk_to_run_h = std::clamp((d.run_distance - d.walk_distance) * 0.25f, 0.15f, 0.45f);
    const float run_to_sprint_h = std::clamp((d.sprint_distance - d.run_distance) * 0.25f, 0.20f, 0.55f);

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

api::ExplorationGait ResolveGaitWithPolicy(float dt, float dist, const FollowDistances& d,
                                           api::ExplorationGait prev_gait, float target_speed, float raw_target_speed,
                                           bool target_decelerating, float& downgrade_elapsed) {
    const api::ExplorationGait raw_gait =
        SelectRawGait(dist, d, prev_gait != api::ExplorationGait::None, prev_gait);
    api::ExplorationGait next_gait = raw_gait;
    const bool target_braking_or_stopped = (raw_target_speed < kTargetStoppedRawSpeed) || target_decelerating;

    if (prev_gait != api::ExplorationGait::None && GaitRank(raw_gait) < GaitRank(prev_gait)) {
        if (prev_gait == api::ExplorationGait::Sprint) {
            if (target_braking_or_stopped && dist <= d.sprint_distance + kHoldSprintOnStopMargin) {
                // Hold Sprint straight into net-lead FastRunStop while the target is braking or stopped
                // so the braking lead always uses the real Sprint stop distance and triggers FastRunStop cleanly.
                next_gait = api::ExplorationGait::Sprint;
                downgrade_elapsed = 0.f;
            } else {
                // Target is moving steadily (e.g. steady Run or Walk): downshift smoothly to Run.
                downgrade_elapsed += dt;
                if (downgrade_elapsed + 1e-4f < kSprintToRunDelaySeconds) {
                    next_gait = api::ExplorationGait::Sprint;
                } else {
                    next_gait = api::ExplorationGait::Run;
                    downgrade_elapsed = 0.f;
                }
            }
        } else if (prev_gait == api::ExplorationGait::Run && raw_gait == api::ExplorationGait::Walk) {
            // Only downshift Run -> Walk when accompanying a genuinely walking target.
            // When the target is stopped or running, hold Run cleanly into RunStop (avoids awkward 2-step Walk).
            const bool target_walking =
                !target_decelerating && target_speed >= kTargetWalkMinSpeed && target_speed <= kTargetWalkMaxSpeed;
            if (target_walking) {
                downgrade_elapsed += dt;
                if (downgrade_elapsed + 1e-4f < kRunToWalkDelaySeconds) {
                    next_gait = api::ExplorationGait::Run;
                } else {
                    next_gait = api::ExplorationGait::Walk;
                    downgrade_elapsed = 0.f;
                }
            } else {
                next_gait = api::ExplorationGait::Run;
                downgrade_elapsed = 0.f;
            }
        }
    } else {
        downgrade_elapsed = 0.f;
    }

    return next_gait;
}

float ComputeSpeedRatio(float dist, const FollowDistances& d, api::ExplorationGait gait, bool in_formation,
                        float target_speed, bool target_decelerating) {
    // Keep speed ratios within the natural humanoid locomotion band [0.88, 1.20].
    switch (gait) {
    case api::ExplorationGait::Walk: {
        const float span = std::max(0.5f, d.run_distance - d.stop_distance);
        const float t = std::clamp((dist - d.stop_distance) / span, 0.f, 1.f);
        return 0.88f + 0.18f * t;
    }
    case api::ExplorationGait::Run: {
        const float span = std::max(0.5f, d.sprint_distance - d.run_distance);
        const float t = std::clamp((dist - d.run_distance) / span, 0.f, 1.f);
        float ratio = 0.90f + (in_formation ? 0.24f : 0.22f) * t;
        if ((target_speed < 2.3f || target_decelerating) && dist < d.run_distance + 0.8f)
            ratio = std::min(ratio, 0.88f);
        return ratio;
    }
    case api::ExplorationGait::Sprint: {
        const float excess = std::max(0.f, dist - d.sprint_distance);
        float ratio = std::min(1.18f, 1.00f + excess * 0.03f);
        if ((target_speed < 3.0f || target_decelerating) && dist < d.sprint_distance + 1.0f)
            ratio = std::min(ratio, 0.95f);
        return ratio;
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

api::Position3 ResolveAnchorGoal(const FollowTickInput& in, float ref_yaw, api::Position3 target_fwd,
                                 api::Position3 target_right, bool has_slot) {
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

    if (!in.peer_positions.empty()) {
        goal = ApplySoftPeerSeparation(goal, in.peer_positions, target_right);
        if (in.sample_navmesh) {
            if (const auto snapped = in.sample_navmesh(goal, 1.5f))
                goal = *snapped;
        }
    }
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
    prev_raw_target_speed_ = 0.f;
    target_decel_hold_ = 0.f;
    has_prev_self_ = false;
    prev_self_ = {};
    self_velocity_ = {};
    has_submitted_goal_ = false;
    last_submitted_goal_ = {};
    resubmit_elapsed_ = 0.f;
    retry_elapsed_ = 0.f;
    downgrade_elapsed_ = 0.f;
    braking_ = false;
    braking_elapsed_ = 0.f;
    braking_min_seconds_ = 0.f;
    braking_max_seconds_ = 0.95f;
    braking_goal_ = {};
    post_stop_elapsed_ = 999.f;
}

FollowController::TargetKinematics FollowController::UpdateTargetKinematics(api::Position3 target_pos, float dt,
                                                                            float inv_dt) {
    TargetKinematics k{};
    if (!has_prev_target_) {
        has_prev_target_ = true;
        prev_target_ = target_pos;
        target_velocity_ = {};
        prev_raw_target_speed_ = 0.f;
        target_decel_hold_ = 0.f;
        return k;
    }

    if (Dist3(target_pos, prev_target_) > 6.0f) {
        target_velocity_ = {};
        prev_raw_target_speed_ = 0.f;
        target_decel_hold_ = 0.f;
    } else {
        k.raw_velocity = {(target_pos.x - prev_target_.x) * inv_dt, 0.f, (target_pos.z - prev_target_.z) * inv_dt};
        k.raw_speed = std::sqrt(k.raw_velocity.x * k.raw_velocity.x + k.raw_velocity.z * k.raw_velocity.z);
        const float alpha = (k.raw_speed < kTargetStoppedRawSpeed) ? std::clamp(dt / 0.03f, 0.45f, 1.0f)
                                                                   : std::clamp(dt / 0.15f, 0.05f, 0.6f);
        target_velocity_.x += (k.raw_velocity.x - target_velocity_.x) * alpha;
        target_velocity_.y = 0.f;
        target_velocity_.z += (k.raw_velocity.z - target_velocity_.z) * alpha;
        const float smoothed_speed =
            std::sqrt(target_velocity_.x * target_velocity_.x + target_velocity_.z * target_velocity_.z);
        if (k.raw_speed < 0.05f && smoothed_speed < 0.35f)
            target_velocity_ = {};

        const float target_accel = (k.raw_speed - prev_raw_target_speed_) * inv_dt;
        const bool instant_decel = (smoothed_speed > 0.8f && k.raw_speed < smoothed_speed * 0.88f) ||
                                   (prev_raw_target_speed_ > 1.2f && target_accel < -3.0f);
        const bool accelerating =
            (k.raw_speed > prev_raw_target_speed_ + 0.35f) || (k.raw_speed > smoothed_speed * 1.02f);
        if (accelerating)
            target_decel_hold_ = 0.f;
        else if (instant_decel)
            target_decel_hold_ = kTargetDecelHoldSeconds;
        else
            target_decel_hold_ = std::max(0.f, target_decel_hold_ - dt);

        k.decelerating = instant_decel || (target_decel_hold_ > 0.f);
        prev_raw_target_speed_ = k.raw_speed;
    }
    prev_target_ = target_pos;
    k.smoothed_speed = std::sqrt(target_velocity_.x * target_velocity_.x + target_velocity_.z * target_velocity_.z);
    return k;
}

float FollowController::UpdateSelfVelocity(api::Position3 self_pos, float dt, float inv_dt) {
    float raw_self_speed = 0.f;
    if (!has_prev_self_) {
        has_prev_self_ = true;
        prev_self_ = self_pos;
        self_velocity_ = {};
        return 0.f;
    }

    const float self_jump = Dist3(self_pos, prev_self_);
    const api::Position3 raw_vel{(self_pos.x - prev_self_.x) * inv_dt, 0.f, (self_pos.z - prev_self_.z) * inv_dt};
    const float candidate_speed = std::sqrt(raw_vel.x * raw_vel.x + raw_vel.z * raw_vel.z);
    if (self_jump > 2.5f || candidate_speed > 15.0f) {
        self_velocity_ = {};
    } else {
        raw_self_speed = candidate_speed;
        // While moving, smooth gently so a single zero-delta render frame never collapses braking lead;
        // while braking/idle, decay rapidly for prompt settle detection.
        const float alpha = (!moving_ && raw_self_speed < 0.15f) ? 0.70f : std::clamp(dt / 0.08f, 0.15f, 0.50f);
        self_velocity_.x += (raw_vel.x - self_velocity_.x) * alpha;
        self_velocity_.y = 0.f;
        self_velocity_.z += (raw_vel.z - self_velocity_.z) * alpha;
    }
    prev_self_ = self_pos;
    return raw_self_speed;
}

bool FollowController::TryBuildTeleportDecision(const FollowTickInput& in, api::Position3 goal, float ref_yaw,
                                                api::Position3 target_fwd, bool has_slot, FollowTickDecision& out) {
    const float dist_to_target = Dist3(in.self_position, in.target_position);
    if (!in.policy.allow_teleport || dist_to_target < in.distances.teleport_distance)
        return false;
    if (in.policy.no_teleport_in_camera && in.in_camera && in.in_camera(in.self_position))
        return false;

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

    Reset();
    has_prev_target_ = true;
    prev_target_ = in.target_position;

    out.command = FollowCommandKind::Teleport;
    out.destination = landing;
    out.teleport_rotation = YawToQuaternion(face_yaw);
    out.gait = api::ExplorationGait::None;
    out.speed_ratio = 1.f;
    out.moving = false;
    return true;
}

bool FollowController::ShouldStopWhileMoving(const FollowTickInput& in, api::Position3 goal, float dist_to_goal,
                                             float stop_threshold, bool has_slot,
                                             const TargetKinematics& target) const {
    const float gx = goal.x - in.self_position.x;
    const float gz = goal.z - in.self_position.z;
    const float horiz_dist = std::sqrt(gx * gx + gz * gz);

    float effective_stop_threshold = stop_threshold;
    if ((target.raw_speed < kTargetStoppedRawSpeed || target.decelerating) && horiz_dist > 1e-3f) {
        const float ux = gx / horiz_dist;
        const float uz = gz / horiz_dist;
        const float self_closing = self_velocity_.x * ux + self_velocity_.z * uz;
        if (self_closing > 0.5f) {
            const float self_coast = EstimateStopCoastMeters(self_closing, current_gait_, in.self_profile);
            float target_coast_credit = 0.f;
            if (target.decelerating && target.raw_speed >= kTargetStoppedRawSpeed) {
                const float target_along = std::max(0.f, target.raw_velocity.x * ux + target.raw_velocity.z * uz);
                target_coast_credit =
                    kTargetCoastCreditFactor * EstimateTargetRemainingCoastMeters(target_along, in.target_profile);
            }
            const float net_lead = std::max(0.f, self_coast - target_coast_credit);
            effective_stop_threshold = has_slot ? std::max(stop_threshold, net_lead) : (stop_threshold + net_lead);
        }
    }

    // Pass-by abort: if the goal already passed behind our facing direction while the target is slow or braking,
    // stop immediately instead of circling back.
    bool overshoot_abort = false;
    if ((target.smoothed_speed < 0.70f || target.decelerating) && horiz_dist > 1e-3f &&
        dist_to_goal < std::max(1.0f, stop_threshold + 0.35f)) {
        api::Position3 self_fwd{}, unused_right{};
        ForwardAndRight(in.self_yaw_degrees, self_fwd, unused_right);
        if (self_fwd.x * gx + self_fwd.z * gz < 0.f)
            overshoot_abort = true;
    }

    return dist_to_goal <= effective_stop_threshold || overshoot_abort;
}

bool FollowController::ServiceBrakingGuard(const FollowTickInput& in, api::Position3 goal, float dist_to_goal,
                                           float start_threshold, float dt, float raw_self_speed, float self_speed,
                                           const TargetKinematics& target) {
    if (!braking_)
        return false;
    braking_elapsed_ += dt;
    if (target.decelerating)
        braking_goal_ = goal;

    const bool target_moved_away =
        !target.decelerating &&
        ((target.raw_speed > 0.35f && Dist2XZ(goal, braking_goal_) > kBrakingTargetMoveCancel) ||
         dist_to_goal > start_threshold + kBrakingFarDistanceCancel);
    const bool settled = braking_elapsed_ + 1e-4f >= braking_min_seconds_ && !in.has_navigation &&
                         in.active_motion == api::ExplorationGait::None && self_speed < kBrakingSettleSpeed &&
                         raw_self_speed < kBrakingSettleSpeed;
    if (target_moved_away || settled || braking_elapsed_ + 1e-4f >= braking_max_seconds_) {
        braking_ = false;
        braking_elapsed_ = 0.f;
        braking_min_seconds_ = 0.f;
        braking_max_seconds_ = 0.95f;
        return false;
    }
    return true;
}

void FollowController::TryEmitPendingTurn(const FollowTickInput& in, float ref_yaw, FollowTickDecision& out) {
    const bool standby_ready = in.in_standby_anim_zone || post_stop_elapsed_ >= kTurnStandbyFallbackSeconds;
    const bool nav_ready =
        in.nav_state == api::ExplorationNavState::Ready || in.nav_state == api::ExplorationNavState::Unknown;
    if (!pending_turn_ || !standby_ready || in.has_navigation || in.active_motion != api::ExplorationGait::None ||
        !nav_ready)
        return;

    pending_turn_ = false;
    if (in.in_formation && in.formation_facing == FormationFacing::MatchHeading) {
        const float desired_yaw = WrapAngleDegrees(ref_yaw + in.slot.yaw_offset_degrees);
        if (std::abs(WrapAngleDegrees(desired_yaw - in.self_yaw_degrees)) > 20.f) {
            api::Position3 desired_fwd{}, unused_right{};
            ForwardAndRight(desired_yaw, desired_fwd, unused_right);
            out.command = FollowCommandKind::TurnInPlace;
            out.turn_direction = desired_fwd;
        }
        return;
    }

    const float dx = in.target_position.x - in.self_position.x;
    const float dz = in.target_position.z - in.self_position.z;
    if (dx * dx + dz * dz > 0.09f) {
        const float desired_yaw = std::atan2(dx, dz) * kRadToDeg;
        if (std::abs(WrapAngleDegrees(desired_yaw - in.self_yaw_degrees)) > 25.f) {
            const float inv = 1.f / std::sqrt(dx * dx + dz * dz);
            out.command = FollowCommandKind::TurnInPlace;
            out.turn_direction = {dx * inv, 0.f, dz * inv};
        }
    }
}

FollowTickDecision FollowController::Tick(const FollowTickInput& in) {
    FollowTickDecision out;
    const float dt = (std::isfinite(in.dt) && in.dt > 0.f) ? std::min(in.dt, 0.25f) : 0.016f;
    const float inv_dt = 1.f / std::max(dt, 1e-3f);
    resubmit_elapsed_ += dt;
    retry_elapsed_ += dt;
    post_stop_elapsed_ = std::min(post_stop_elapsed_ + dt, 999.f);

    // 1. Update target and follower horizontal kinematics.
    const TargetKinematics target = UpdateTargetKinematics(in.target_position, dt, inv_dt);
    const float raw_self_speed = UpdateSelfVelocity(in.self_position, dt, inv_dt);
    const float self_speed = std::sqrt(self_velocity_.x * self_velocity_.x + self_velocity_.z * self_velocity_.z);

    // 2. Resolve anchor goal (formation slot with narrow-terrain contraction, manual offset, or target ring).
    const float ref_yaw = in.in_formation ? in.formation_heading_yaw_degrees : in.target_yaw_degrees;
    api::Position3 target_fwd{}, target_right{};
    ForwardAndRight(ref_yaw, target_fwd, target_right);
    const bool has_manual_slot = std::abs(in.slot.lateral_x) > 1e-3f || std::abs(in.slot.longitudinal_z) > 1e-3f;
    const bool has_slot = in.in_formation || has_manual_slot;
    const api::Position3 goal = ResolveAnchorGoal(in, ref_yaw, target_fwd, target_right, has_slot);

    // 3. Catch-up teleport when beyond teleport_distance (honoring camera visibility policy).
    if (TryBuildTeleportDecision(in, goal, ref_yaw, target_fwd, has_slot, out))
        return out;

    // Note: Do not gate SubmitMove on !in.on_navmesh. The native navigation backend projects mild
    // off-NavMesh starts back onto the mesh smoothly; SceneFollow escalates to local snap only on reject/stall.

    // 4. Short forward lookahead while the target is actively moving and not decelerating.
    api::Position3 predicted_goal = goal;
    if (target.smoothed_speed > 0.35f && target.raw_speed > 0.20f && !target.decelerating) {
        const float lookahead_dist = std::min(1.2f, target.smoothed_speed * 0.18f);
        const float scale = lookahead_dist / target.smoothed_speed;
        predicted_goal.x += target_velocity_.x * scale;
        predicted_goal.z += target_velocity_.z * scale;
    }

    const float dist_to_goal = Dist3(in.self_position, goal);
    const float start_threshold = has_slot
                                      ? std::clamp(in.distances.stop_distance * 0.65f, 0.55f, 0.85f)
                                      : std::max(in.distances.walk_distance, in.distances.stop_distance + 0.30f);
    const float stop_threshold =
        has_slot ? std::clamp(start_threshold * 0.50f, 0.28f, 0.42f) : in.distances.stop_distance;

    // 5. Moving <-> Idle state machine (net braking lead, brake guard, anti-bounce buffer, StandBy-gated turn).
    if (moving_) {
        if (ShouldStopWhileMoving(in, goal, dist_to_goal, stop_threshold, has_slot, target)) {
            const api::ExplorationGait stopped_gait = current_gait_;
            moving_ = false;
            pending_turn_ = true;
            current_gait_ = api::ExplorationGait::None;
            has_submitted_goal_ = false;
            downgrade_elapsed_ = 0.f;
            braking_ = true;
            braking_elapsed_ = 0.f;
            braking_min_seconds_ = MinBrakingGuardSeconds(stopped_gait);
            braking_max_seconds_ = MaxBrakingGuardSeconds(stopped_gait);
            braking_goal_ = goal;
            post_stop_elapsed_ = 0.f;
            out.command = FollowCommandKind::Stop;
            out.gait = api::ExplorationGait::None;
            out.speed_ratio = 1.f;
            out.moving = false;
            return out;
        }
    } else {
        if (ServiceBrakingGuard(in, goal, dist_to_goal, start_threshold, dt, raw_self_speed, self_speed, target)) {
            out.moving = false;
            out.gait = api::ExplorationGait::None;
            out.speed_ratio = 1.f;
            return out;
        }

        float effective_start_threshold = start_threshold;
        if (target.smoothed_speed < 0.35f && target.raw_speed < 0.35f && post_stop_elapsed_ < kAntiBounceDurationSeconds)
            effective_start_threshold += kAntiBounceBufferMeters;

        if (dist_to_goal > effective_start_threshold) {
            moving_ = true;
            pending_turn_ = false;
        } else {
            TryEmitPendingTurn(in, ref_yaw, out);
            out.moving = false;
            out.gait = api::ExplorationGait::None;
            out.speed_ratio = 1.f;
            return out;
        }
    }

    // 6. Moving: target-aware gait selection, natural speed feathering, and waypoint submission.
    const api::ExplorationGait prev_gait = current_gait_;
    const api::ExplorationGait next_gait = ResolveGaitWithPolicy(
        dt, dist_to_goal, in.distances, prev_gait, target.smoothed_speed, target.raw_speed, target.decelerating,
        downgrade_elapsed_);
    current_gait_ = next_gait;
    out.gait = next_gait;
    out.speed_ratio = ComputeSpeedRatio(dist_to_goal, in.distances, next_gait, in.in_formation, target.smoothed_speed,
                                        target.decelerating);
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
