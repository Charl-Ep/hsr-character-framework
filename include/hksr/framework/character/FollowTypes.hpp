#pragma once
#include <cstdint>
#include <string>

namespace hksr::framework {
enum class FollowMode { Disabled, Player, Instance };

struct FollowPolicy {
    bool allow_teleport = true;
    bool no_teleport_in_camera = true;
    bool keep_across_scene_teleport = true;
    bool auto_snap_off_navmesh = true;
    bool avoid_target = false;

    bool operator==(const FollowPolicy& o) const {
        return allow_teleport == o.allow_teleport && no_teleport_in_camera == o.no_teleport_in_camera &&
               keep_across_scene_teleport == o.keep_across_scene_teleport &&
               auto_snap_off_navmesh == o.auto_snap_off_navmesh && avoid_target == o.avoid_target;
    }
    bool operator!=(const FollowPolicy& o) const {
        return !(*this == o);
    }
};

struct FollowDistances {
    float stop_distance = 2.0f;
    float walk_distance = 2.8f;
    float run_distance = 5.0f;
    float sprint_distance = 9.0f;
    float teleport_distance = 18.0f;

    bool operator==(const FollowDistances& o) const {
        return stop_distance == o.stop_distance && walk_distance == o.walk_distance &&
               run_distance == o.run_distance && sprint_distance == o.sprint_distance &&
               teleport_distance == o.teleport_distance;
    }
    bool operator!=(const FollowDistances& o) const {
        return !(*this == o);
    }
};

struct FollowIntent {
    FollowMode mode = FollowMode::Disabled;
    std::uint64_t target = 0;
    FollowDistances distances;
    bool use_global_policy = true;
    FollowPolicy policy_override;
    float slot_offset_x = 0.f;  // optional local lateral offset when not driven by a formation
    float slot_offset_z = 0.f;  // optional local longitudinal offset when not driven by a formation

    FollowPolicy EffectivePolicy(const FollowPolicy& global) const {
        return use_global_policy ? global : policy_override;
    }

    bool operator==(const FollowIntent& o) const {
        return mode == o.mode && target == o.target && distances == o.distances &&
               use_global_policy == o.use_global_policy && policy_override == o.policy_override &&
               slot_offset_x == o.slot_offset_x && slot_offset_z == o.slot_offset_z;
    }
    bool operator!=(const FollowIntent& o) const {
        return !(*this == o);
    }
};

enum class FollowBackendKind { None, Exploration };

enum class FollowPhase {
    Disabled,
    Waiting,
    Following,
    Paused,
    OffNavMesh,
    TargetUnavailable,
    Failed
};

struct FollowStatus {
    FollowIntent intent;
    FollowPolicy effective_policy;
    FollowBackendKind backend = FollowBackendKind::None;
    FollowPhase phase = FollowPhase::Disabled;
    std::string gait;
    bool attached_navigation = false;
    bool on_navmesh = true;
    std::string formation_id;
    int assigned_slot = 0; // 1-based live slot index when in a formation, 0 otherwise
    std::string notice;
    std::string error;
};

inline const char* FollowModeName(FollowMode mode) {
    switch (mode) {
    case FollowMode::Disabled:
        return "disabled";
    case FollowMode::Player:
        return "player";
    case FollowMode::Instance:
        return "instance";
    }
    return "disabled";
}

inline const char* FollowBackendName(FollowBackendKind kind) {
    switch (kind) {
    case FollowBackendKind::None:
        return "none";
    case FollowBackendKind::Exploration:
        return "exploration";
    }
    return "none";
}

inline const char* FollowPhaseName(FollowPhase phase) {
    switch (phase) {
    case FollowPhase::Disabled:
        return "disabled";
    case FollowPhase::Waiting:
        return "waiting";
    case FollowPhase::Following:
        return "following";
    case FollowPhase::Paused:
        return "paused";
    case FollowPhase::OffNavMesh:
        return "off_navmesh";
    case FollowPhase::TargetUnavailable:
        return "target_unavailable";
    case FollowPhase::Failed:
        return "failed";
    }
    return "disabled";
}
} // namespace hksr::framework
