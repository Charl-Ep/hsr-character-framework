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
    api::ExplorationGait active_motion = api::ExplorationGait::None;
    api::ExplorationNavState nav_state = api::ExplorationNavState::Ready;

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
    bool moving_ = false;
    bool pending_turn_ = false;
    api::ExplorationGait current_gait_ = api::ExplorationGait::None;

    bool has_prev_target_ = false;
    api::Position3 prev_target_{};
    api::Position3 target_velocity_{};

    bool has_submitted_goal_ = false;
    api::Position3 last_submitted_goal_{};
    float resubmit_elapsed_ = 0.f;
    float retry_elapsed_ = 0.f;
};

} // namespace hksr::framework
