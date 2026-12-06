#pragma once
#include <hksr/math/SpatialTypes.hpp>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {

enum class FormationFacing {
    MatchHeading,
    FaceTarget
};

inline const char* FormationFacingName(FormationFacing facing) {
    switch (facing) {
    case FormationFacing::MatchHeading:
        return "match_heading";
    case FormationFacing::FaceTarget:
        return "face_target";
    }
    return "match_heading";
}

struct FormationSlot {
    float lateral_x = 0.f;          // +X = right of reference heading (meters)
    float longitudinal_z = -1.6f;   // +Z = forward, -Z = behind (meters)
    float yaw_offset_degrees = 0.f; // relative heading offset when facing == MatchHeading

    bool operator==(const FormationSlot& o) const {
        return lateral_x == o.lateral_x && longitudinal_z == o.longitudinal_z &&
               yaw_offset_degrees == o.yaw_offset_degrees;
    }
    bool operator!=(const FormationSlot& o) const {
        return !(*this == o);
    }
};

struct FollowFormation {
    std::string id;
    std::string name;
    bool builtin = false;
    FormationFacing facing = FormationFacing::MatchHeading;
    bool rotate_on_idle_turn = false;
    std::vector<FormationSlot> slots;

    bool operator==(const FollowFormation& o) const {
        return id == o.id && name == o.name && builtin == o.builtin && facing == o.facing &&
               rotate_on_idle_turn == o.rotate_on_idle_turn && slots == o.slots;
    }
    bool operator!=(const FollowFormation& o) const {
        return !(*this == o);
    }
};

struct FollowFormationLibrary {
    // Empty means "Free" (no formation slots; individual follow distances/offsets apply).
    std::string active_formation_id;
    std::vector<FollowFormation> formations;

    bool operator==(const FollowFormationLibrary& o) const {
        return active_formation_id == o.active_formation_id && formations == o.formations;
    }
    bool operator!=(const FollowFormationLibrary& o) const {
        return !(*this == o);
    }
};

std::vector<FollowFormation> BuiltinFollowFormations();
std::optional<FollowFormation> FindBuiltinFollowFormation(std::string_view id);
FollowFormationLibrary DefaultFollowFormationLibrary();
const FollowFormation* FindFollowFormation(const FollowFormationLibrary& library, std::string_view id);
FollowFormation* FindFollowFormation(FollowFormationLibrary& library, std::string_view id);

void ValidateFollowFormation(const FollowFormation& formation);
void ValidateFollowFormationLibrary(const FollowFormationLibrary& library);
FollowFormationLibrary NormalizeFollowFormationLibrary(FollowFormationLibrary library);

// Resolves a 0-based slot index for a formation. Indices past slots.size() extrapolate cleanly
// along the tail step vector so extra followers never stack on the same point.
FormationSlot ResolveFormationSlot(const FollowFormation& formation, std::size_t slot_index);

struct FormationMemberInput {
    std::uint64_t id = 0;
    std::optional<api::Position3> position;
};

struct FormationFramePlan {
    std::string formation_id;
    float reference_yaw_degrees = 0.f;
    FormationFacing facing = FormationFacing::FaceTarget;
    std::map<std::uint64_t, std::size_t> assigned_slots;
    std::vector<FormationSlot> slots;
};

// Tracks the smooth formation heading and matches followers to the occupied slot prefix.
class FormationHeadingTracker {
  public:
    void Reset();
    FormationFramePlan Update(float dt, api::Position3 leader_pos, float leader_yaw_degrees,
                              const FollowFormation& formation, const std::vector<FormationMemberInput>& members);

  private:
    std::string last_formation_id_;
    float heading_yaw_deg_ = 0.f;
    std::optional<api::Position3> prev_leader_pos_;
    std::map<std::uint64_t, std::size_t> previous_slots_;
};

// Serialization helpers implemented in src/serialization/FollowFormationCodec.cpp.
std::string EncodeFollowFormations(const FollowFormationLibrary& library);
FollowFormationLibrary DecodeFollowFormations(const std::string& json_text);

} // namespace hksr::framework
