#pragma once
#include <hksr/control/ExplorationNavigation.hpp>
#include <hksr/framework/character/FollowFormation.hpp>
#include <hksr/framework/character/FollowTypes.hpp>
#include <functional>
#include <optional>
#include <vector>

namespace hksr::framework {

// Local-space formation offset relative to the reference heading (+X right, +Z forward).
struct FollowSlotOffset {
    float lateral_x = 0.f;
    float longitudinal_z = 0.f;
    float yaw_offset_degrees = 0.f;
};

struct FollowTickInput {
    float dt = 0.016f;
    FollowDistances distances;
    FollowPolicy policy;
    FollowSlotOffset slot;

    bool in_formation = false;
    float formation_heading_yaw_degrees = 0.f;
    FormationFacing formation_facing = FormationFacing::FaceTarget;

    api::Position3 self_position{};
    float self_yaw_degrees = 0.f;

    api::Position3 target_position{};
    float target_yaw_degrees = 0.f;

    // Positions of other active followers in the same scene for lightweight anti-overlap separation.
    std::vector<api::Position3> peer_positions;

    bool has_navigation = false;
    bool on_navmesh = true;
    bool in_standby_anim_zone = true;
    api::ExplorationGait active_motion = api::ExplorationGait::None;
    api::ExplorationNavState nav_state = api::ExplorationNavState::Ready;
    api::ExplorationMovementProfile self_profile;
    api::ExplorationMovementProfile target_profile;

    std::function<std::optional<api::Position3>(api::Position3, float)> sample_navmesh;
    std::function<bool(api::Position3)> in_camera;
};

enum class FollowCommandKind {
    None,
    SubmitMove,
    UpdateGait,
    Stop,
    Teleport,
    TurnInPlace
};

struct FollowTickDecision {
    FollowCommandKind command = FollowCommandKind::None;
    api::Position3 destination{};
    api::Rotation4 teleport_rotation{0.f, 0.f, 0.f, 1.f};
    api::Position3 turn_direction{};
    api::ExplorationGait gait = api::ExplorationGait::None;
    bool update_existing = false;
    float speed_ratio = 1.f;
    bool moving = false;
};

// Pure Framework decision controller driving ExplorationNavigationSession for all
// exploration-capable actors (official and external exploration carriers).
class FollowController {
  public:
    void Reset();
    FollowTickDecision Tick(const FollowTickInput& input);

    bool IsMoving() const { return moving_; }
    api::ExplorationGait DesiredGait() const { return current_gait_; }

  private:
    struct TargetKinematics {
        api::Position3 raw_velocity{};
        float raw_speed = 0.f;
        float smoothed_speed = 0.f;
        bool decelerating = false;
    };

    TargetKinematics UpdateTargetKinematics(api::Position3 target_pos, float dt, float inv_dt);
    float UpdateSelfVelocity(api::Position3 self_pos, float dt, float inv_dt);
    bool TryBuildTeleportDecision(const FollowTickInput& in, api::Position3 goal, float ref_yaw,
                                  api::Position3 target_fwd, bool has_slot, FollowTickDecision& out);
    bool ShouldStopWhileMoving(const FollowTickInput& in, api::Position3 goal, float dist_to_goal,
                               float stop_threshold, bool has_slot, const TargetKinematics& target) const;
    bool ServiceBrakingGuard(const FollowTickInput& in, api::Position3 goal, float dist_to_goal,
                             float start_threshold, float dt, float raw_self_speed, float self_speed,
                             const TargetKinematics& target);
    void TryEmitPendingTurn(const FollowTickInput& in, float ref_yaw, FollowTickDecision& out);

    bool moving_ = false;
    bool pending_turn_ = false;
    api::ExplorationGait current_gait_ = api::ExplorationGait::None;

    bool has_prev_target_ = false;
    api::Position3 prev_target_{};
    api::Position3 target_velocity_{};
    float prev_raw_target_speed_ = 0.f;
    float target_decel_hold_ = 0.f;

    bool has_prev_self_ = false;
    api::Position3 prev_self_{};
    api::Position3 self_velocity_{};

    bool has_submitted_goal_ = false;
    api::Position3 last_submitted_goal_{};
    float resubmit_elapsed_ = 0.f;
    float retry_elapsed_ = 0.f;
    float downgrade_elapsed_ = 0.f;

    bool braking_ = false;
    float braking_elapsed_ = 0.f;
    float braking_min_seconds_ = 0.f;
    float braking_max_seconds_ = 0.95f;
    api::Position3 braking_goal_{};
    float post_stop_elapsed_ = 999.f;
};

} // namespace hksr::framework
