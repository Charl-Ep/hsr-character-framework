#pragma once
#include <hksr/model/ArtSecondaryMotion.hpp>
#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
enum class TwistBoneMode { FollowChild, CounterParent };

struct TwistBoneDriver {
    std::string target;
    std::string parent;
    std::string source;
    TwistBoneMode mode = TwistBoneMode::FollowChild;
    std::array<float, 3> axis{1.f, 0.f, 0.f};
    float ratio = 0.5f;
    std::array<float, 4> source_rest_rotation{0.f, 0.f, 0.f, 1.f};
    std::array<float, 4> target_rest_rotation{0.f, 0.f, 0.f, 1.f};
};

struct FollowerBoneDriver {
    std::string target;
    std::string parent;
    std::string source;
    float ratio = 1.f;
    std::array<float, 4> source_rest_rotation{0.f, 0.f, 0.f, 1.f};
    std::array<float, 4> target_rest_rotation{0.f, 0.f, 0.f, 1.f};
};

struct AngleBlendShapeDriver {
    std::string shape;
    std::string parent;
    std::string child;
    std::array<float, 3> rest_direction{1.f, 0.f, 0.f};
    std::array<float, 3> bend_direction{0.f, 0.f, 0.f}; // zero vector = unsigned bend magnitude
    std::array<float, 4> child_rest_rotation{0.f, 0.f, 0.f, 1.f};
    float start_degrees = 15.f;
    float full_degrees = 120.f;
    float max_weight = 100.f;
};

struct OscillatorModifier {
    std::string setting_id;
    float setting_min = 0.f;
    float setting_pivot = 0.f;
    float setting_max = 100.f;
    float frequency_scale_at_min = 1.f;
    float frequency_scale_at_max = 1.f;
    float damping_scale_at_min = 1.f;
    float damping_scale_at_max = 1.f;
    float gain_scale_at_min = 1.f;
    float gain_scale_at_max = 1.f;
    float max_degrees_scale_at_min = 1.f;
    float max_degrees_scale_at_max = 1.f;
};

struct DampedOscillatorDriver {
    std::string target;
    std::string parent;
    std::array<float, 3> rest_axis{1.f, 0.f, 0.f};
    std::array<float, 4> target_rest_rotation{0.f, 0.f, 0.f, 1.f};
    std::string setting_id;
    float setting_min = 0.f;
    float setting_max = 100.f;
    float natural_frequency_hz = 5.f;
    float natural_frequency_hz_at_max = 5.f;
    float damping_ratio = 0.3f;
    float damping_ratio_at_max = 0.3f;
    float lever_length = 0.05f;
    float lever_length_at_max = 0.05f;
    float gain = 1.f;
    float gain_at_max = 1.f;
    float max_degrees = 25.f;
    float max_degrees_at_max = 25.f;
    std::vector<OscillatorModifier> modifiers;
};

struct DampedOscillatorState {
    bool initialized = false;
    std::array<float, 3> prev_rest_world{};
    std::array<float, 3> mass_pos_world{};
    std::array<float, 3> mass_vel_world{};
};

struct PoseDriverInput {
    std::vector<TwistBoneDriver> twist_bones;
    std::vector<FollowerBoneDriver> follower_bones;
    std::vector<AngleBlendShapeDriver> angle_blendshapes;
    std::vector<DampedOscillatorDriver> damped_oscillators;
};

void ValidatePoseDriverInput(const PoseDriverInput& input);
PoseDriverInput ParsePoseDrivers(std::string_view text, std::vector<std::string>* ignored_fields = nullptr);

// Pure math evaluation over world-space SpringPose samples (Unity quaternion x,y,z,w).
std::array<float, 4> EvaluateTwistBone(const TwistBoneDriver& driver, const api::SpringPose& parent_pose,
                                       const api::SpringPose& source_pose);
std::array<float, 4> EvaluateFollowerBone(const FollowerBoneDriver& driver, const api::SpringPose& parent_pose,
                                          const api::SpringPose& source_pose);
float EvaluateAngleBlendShape(const AngleBlendShapeDriver& driver, const api::SpringPose& parent_pose,
                              const api::SpringPose& child_pose);
std::array<float, 4> EvaluateDampedOscillator(const DampedOscillatorDriver& driver, DampedOscillatorState& state,
                                              const api::SpringPose& parent_pose, const api::SpringPose& target_pose,
                                              float dt_seconds, float setting_value = 0.f,
                                              const float* modifier_values = nullptr, std::size_t modifier_count = 0);
} // namespace hksr::framework
