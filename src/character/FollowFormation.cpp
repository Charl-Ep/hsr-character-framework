#include <hksr/framework/character/FollowFormation.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
constexpr float kDegToRad = 0.01745329252f;
constexpr float kRadToDeg = 57.295779513f;
constexpr float kLn2 = 0.69314718056f;
constexpr float kMaxOffsetMeters = 12.0f;
constexpr double kSlotChangeCostMeters = 0.20;

float WrapAngleDegrees(float deg) {
    while (deg > 180.f)
        deg -= 360.f;
    while (deg < -180.f)
        deg += 360.f;
    return deg;
}

float BlendAngleDegrees(float current, float target, float alpha) {
    const float delta = WrapAngleDegrees(target - current);
    return WrapAngleDegrees(current + delta * std::clamp(alpha, 0.f, 1.f));
}

void ForwardAndRight(float yaw_deg, api::Position3& forward, api::Position3& right) {
    const float rad = yaw_deg * kDegToRad;
    const float s = std::sin(rad);
    const float c = std::cos(rad);
    forward = {s, 0.f, c};
    right = {c, 0.f, -s};
}

api::Position3 SlotToWorld(api::Position3 leader_pos, float heading_yaw_deg, const FormationSlot& slot) {
    api::Position3 fwd{}, right{};
    ForwardAndRight(heading_yaw_deg, fwd, right);
    return {leader_pos.x + right.x * slot.lateral_x + fwd.x * slot.longitudinal_z, leader_pos.y,
            leader_pos.z + right.z * slot.lateral_x + fwd.z * slot.longitudinal_z};
}

float Dist3(api::Position3 a, api::Position3 b) {
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

std::map<std::uint64_t, std::size_t> MatchFormationSlots(std::vector<FormationMemberInput> members,
                                                       const std::vector<api::Position3>& positions,
                                                       const std::map<std::uint64_t, std::size_t>& previous) {
    const auto count = members.size();
    std::sort(members.begin(), members.end(), [](const auto& a, const auto& b) { return a.id < b.id; });
    std::vector<std::vector<double>> costs(count, std::vector<double>(count));
    for (std::size_t row = 0; row < count; ++row) {
        const auto& member = members[row];
        const auto old_slot = previous.find(member.id);
        for (std::size_t slot = 0; slot < count; ++slot) {
            if (member.position) {
                const auto distance = std::hypot(double(member.position->x) - positions[slot].x,
                                                 double(member.position->z) - positions[slot].z);
                if (std::isfinite(distance))
                    costs[row][slot] = distance;
            }
            // Near ties should not send followers back and forth between slots.
            if (old_slot != previous.end() && old_slot->second < count && old_slot->second != slot)
                costs[row][slot] += kSlotChangeCostMeters;
        }
    }

    // Hungarian assignment. Find an augmenting path for each member, starting from dummy slot 0.
    std::vector<double> member_potential(count + 1), slot_potential(count + 1);
    std::vector<std::size_t> occupant(count + 1), parent(count + 1);
    for (std::size_t member = 1; member <= count; ++member) {
        occupant[0] = member;
        std::vector<double> slack(count + 1, std::numeric_limits<double>::infinity());
        std::vector<bool> visited(count + 1);
        std::size_t slot = 0;
        do {
            visited[slot] = true;
            const auto row = occupant[slot];
            double delta = std::numeric_limits<double>::infinity();
            std::size_t next = 0;
            for (std::size_t candidate = 1; candidate <= count; ++candidate) {
                if (visited[candidate])
                    continue;
                const auto reduced_cost = costs[row - 1][candidate - 1] - member_potential[row] -
                                          slot_potential[candidate];
                if (reduced_cost < slack[candidate]) {
                    slack[candidate] = reduced_cost;
                    parent[candidate] = slot;
                }
                if (slack[candidate] < delta) {
                    delta = slack[candidate];
                    next = candidate;
                }
            }
            for (std::size_t candidate = 0; candidate <= count; ++candidate) {
                if (visited[candidate]) {
                    member_potential[occupant[candidate]] += delta;
                    slot_potential[candidate] -= delta;
                } else {
                    slack[candidate] -= delta;
                }
            }
            slot = next;
        } while (occupant[slot] != 0);
        do {
            const auto next = parent[slot];
            occupant[slot] = occupant[next];
            slot = next;
        } while (slot != 0);
    }

    std::map<std::uint64_t, std::size_t> assigned;
    for (std::size_t slot = 1; slot <= count; ++slot)
        assigned.emplace(members[occupant[slot] - 1].id, slot - 1);
    return assigned;
}
} // namespace

std::vector<FollowFormation> BuiltinFollowFormations() {
    return {
        FollowFormation{
            "column",
            "Column",
            true,
            FormationFacing::MatchHeading,
            false,
            {{0.0f, -1.6f, 0.f}, {0.0f, -3.0f, 0.f}, {0.0f, -4.4f, 0.f}, {0.0f, -5.8f, 0.f}},
        },
        FollowFormation{
            "row",
            "Row",
            true,
            FormationFacing::MatchHeading,
            false,
            {{-1.4f, -1.2f, 0.f}, {1.4f, -1.2f, 0.f}, {-2.8f, -1.2f, 0.f}, {2.8f, -1.2f, 0.f}},
        },
        FollowFormation{
            "triangle",
            "Triangle",
            true,
            FormationFacing::MatchHeading,
            false,
            {{-1.1f, -1.5f, 0.f}, {1.1f, -1.5f, 0.f}, {-2.2f, -2.8f, 0.f}, {2.2f, -2.8f, 0.f}},
        },
        FollowFormation{
            "escort",
            "Escort",
            true,
            FormationFacing::MatchHeading,
            false,
            {{-1.3f, -0.3f, 0.f}, {1.3f, -0.3f, 0.f}, {-1.5f, -1.8f, 0.f}, {1.5f, -1.8f, 0.f}},
        },
    };
}

std::optional<FollowFormation> FindBuiltinFollowFormation(std::string_view id) {
    for (const auto& preset : BuiltinFollowFormations()) {
        if (preset.id == id)
            return preset;
    }
    return std::nullopt;
}

FollowFormationLibrary DefaultFollowFormationLibrary() {
    return {{}, BuiltinFollowFormations()};
}

const FollowFormation* FindFollowFormation(const FollowFormationLibrary& library, std::string_view id) {
    if (id.empty())
        return nullptr;
    for (const auto& f : library.formations) {
        if (f.id == id)
            return &f;
    }
    return nullptr;
}

FollowFormation* FindFollowFormation(FollowFormationLibrary& library, std::string_view id) {
    if (id.empty())
        return nullptr;
    for (auto& f : library.formations) {
        if (f.id == id)
            return &f;
    }
    return nullptr;
}

void ValidateFollowFormation(const FollowFormation& formation) {
    if (formation.id.empty() || formation.id.find('\0') != std::string::npos || formation.id.size() > 64)
        throw std::invalid_argument("formation id must be non-empty and at most 64 bytes");
    if (formation.name.empty() || formation.name.find('\0') != std::string::npos || formation.name.size() > 128)
        throw std::invalid_argument("formation name must be non-empty and at most 128 bytes");
    if (formation.facing != FormationFacing::MatchHeading && formation.facing != FormationFacing::FaceTarget)
        throw std::invalid_argument("unknown formation facing mode");
    if (formation.slots.empty() || formation.slots.size() > 32)
        throw std::invalid_argument("formation must have between 1 and 32 slots");
    for (const auto& slot : formation.slots) {
        if (!std::isfinite(slot.lateral_x) || !std::isfinite(slot.longitudinal_z) ||
            !std::isfinite(slot.yaw_offset_degrees))
            throw std::invalid_argument("formation slot coordinates must be finite");
        if (std::abs(slot.lateral_x) > kMaxOffsetMeters || std::abs(slot.longitudinal_z) > kMaxOffsetMeters)
            throw std::invalid_argument("formation slot offset exceeds +/-12 m range");
        if (std::abs(slot.yaw_offset_degrees) > 180.f)
            throw std::invalid_argument("formation slot yaw offset must be within [-180, 180]");
    }
}

void ValidateFollowFormationLibrary(const FollowFormationLibrary& library) {
    if (library.active_formation_id.find('\0') != std::string::npos)
        throw std::invalid_argument("invalid active formation id");
    std::set<std::string> seen;
    for (const auto& formation : library.formations) {
        ValidateFollowFormation(formation);
        if (!seen.insert(formation.id).second)
            throw std::invalid_argument("duplicate formation id: " + formation.id);
    }
    if (!library.active_formation_id.empty() && !seen.count(library.active_formation_id))
        throw std::invalid_argument("active formation id does not exist: " + library.active_formation_id);
}

FollowFormationLibrary NormalizeFollowFormationLibrary(FollowFormationLibrary library) {
    FollowFormationLibrary out;
    std::map<std::string, FollowFormation> by_id;
    std::vector<std::string> custom_order;
    for (auto& f : library.formations) {
        if (f.id.empty())
            continue;
        const std::string id = f.id;
        const bool is_builtin = FindBuiltinFollowFormation(id).has_value();
        f.builtin = is_builtin;
        if (by_id.emplace(id, std::move(f)).second && !is_builtin)
            custom_order.push_back(id);
    }
    std::set<std::string> emitted;
    for (auto preset : BuiltinFollowFormations()) {
        const auto it = by_id.find(preset.id);
        if (it != by_id.end()) {
            it->second.builtin = true;
            out.formations.push_back(std::move(it->second));
        } else {
            out.formations.push_back(std::move(preset));
        }
        emitted.insert(out.formations.back().id);
    }
    for (const auto& id : custom_order) {
        if (emitted.count(id))
            continue;
        auto it = by_id.find(id);
        if (it != by_id.end()) {
            it->second.builtin = false;
            out.formations.push_back(std::move(it->second));
            emitted.insert(id);
        }
    }
    if (!library.active_formation_id.empty() && emitted.count(library.active_formation_id))
        out.active_formation_id = std::move(library.active_formation_id);
    ValidateFollowFormationLibrary(out);
    return out;
}

FormationSlot ResolveFormationSlot(const FollowFormation& formation, std::size_t slot_index) {
    FormationSlot slot{};
    if (formation.slots.empty()) {
        slot = {0.f, -1.6f * static_cast<float>(slot_index + 1), 0.f};
    } else if (slot_index < formation.slots.size()) {
        slot = formation.slots[slot_index];
    } else {
        const std::size_t n = formation.slots.size();
        const std::size_t overflow = slot_index - (n - 1);
        const auto& tail = formation.slots.back();
        if (n >= 2) {
            // Extrapolate parity-aware if paired left/right rows exist (n >= 4 with alternating sign),
            // otherwise extend along the last two slots' step vector (clamped backward if degenerate).
            const auto& prev = formation.slots[n - 2];
            if (n >= 4 && (tail.lateral_x * prev.lateral_x < -0.05f)) {
                const auto& pair_anchor = formation.slots[n - 2 + (slot_index % 2)];
                const auto& prev_row = formation.slots[n - 4 + (slot_index % 2)];
                const std::size_t extra_rows = (slot_index - n) / 2 + 1;
                float step_x = pair_anchor.lateral_x - prev_row.lateral_x;
                float step_z = pair_anchor.longitudinal_z - prev_row.longitudinal_z;
                if (std::abs(step_x) < 0.05f && std::abs(step_z) < 0.05f)
                    step_z = -1.4f;
                slot.lateral_x = std::clamp(pair_anchor.lateral_x + step_x * static_cast<float>(extra_rows),
                                            -kMaxOffsetMeters, kMaxOffsetMeters);
                slot.longitudinal_z = std::clamp(pair_anchor.longitudinal_z + step_z * static_cast<float>(extra_rows),
                                                 -kMaxOffsetMeters, kMaxOffsetMeters);
                slot.yaw_offset_degrees = pair_anchor.yaw_offset_degrees;
            } else {
                float step_x = tail.lateral_x - prev.lateral_x;
                float step_z = tail.longitudinal_z - prev.longitudinal_z;
                if (std::abs(step_x) < 0.05f && std::abs(step_z) < 0.05f)
                    step_z = -1.4f;
                slot.lateral_x = std::clamp(tail.lateral_x + step_x * static_cast<float>(overflow), -kMaxOffsetMeters,
                                            kMaxOffsetMeters);
                slot.longitudinal_z = std::clamp(tail.longitudinal_z + step_z * static_cast<float>(overflow),
                                                 -kMaxOffsetMeters, kMaxOffsetMeters);
                slot.yaw_offset_degrees = tail.yaw_offset_degrees;
            }
        } else {
            slot.lateral_x = tail.lateral_x;
            slot.longitudinal_z =
                std::clamp(tail.longitudinal_z - 1.4f * static_cast<float>(overflow), -kMaxOffsetMeters, kMaxOffsetMeters);
            slot.yaw_offset_degrees = tail.yaw_offset_degrees;
        }
    }

    return slot;
}

void FormationHeadingTracker::Reset() {
    last_formation_id_.clear();
    heading_yaw_deg_ = 0.f;
    prev_leader_pos_.reset();
    previous_slots_.clear();
}

FormationFramePlan FormationHeadingTracker::Update(float dt, api::Position3 leader_pos, float leader_yaw_degrees,
                                                   const FollowFormation& formation,
                                                   const std::vector<FormationMemberInput>& members) {
    const float clamped_dt = (std::isfinite(dt) && dt > 0.f) ? std::min(dt, 0.25f) : 0.016f;
    const float norm_leader_yaw = WrapAngleDegrees(leader_yaw_degrees);

    if (last_formation_id_ != formation.id) {
        last_formation_id_ = formation.id;
        previous_slots_.clear();
    }

    if (!prev_leader_pos_ || Dist3(leader_pos, *prev_leader_pos_) > 6.0f) {
        // Initialize or rebase after a leader teleport.
        heading_yaw_deg_ = norm_leader_yaw;
        previous_slots_.clear();
    } else {
        const float dx = leader_pos.x - prev_leader_pos_->x;
        const float dz = leader_pos.z - prev_leader_pos_->z;
        const float horiz_speed = std::sqrt(dx * dx + dz * dz) / std::max(clamped_dt, 1e-3f);
        if (horiz_speed > 0.35f) {
            const float move_yaw = std::atan2(dx, dz) * kRadToDeg;
            const float alpha = 1.f - std::exp(-clamped_dt * kLn2 / 0.40f);
            heading_yaw_deg_ = BlendAngleDegrees(heading_yaw_deg_, move_yaw, alpha);
        } else if (formation.rotate_on_idle_turn) {
            const float alpha = 1.f - std::exp(-clamped_dt * kLn2 / 0.25f);
            heading_yaw_deg_ = BlendAngleDegrees(heading_yaw_deg_, norm_leader_yaw, alpha);
        }
    }
    prev_leader_pos_ = leader_pos;

    FormationFramePlan plan;
    plan.formation_id = formation.id;
    plan.reference_yaw_degrees = heading_yaw_deg_;
    plan.facing = formation.facing;
    std::vector<api::Position3> slot_positions;
    plan.slots.reserve(members.size());
    slot_positions.reserve(members.size());
    for (std::size_t index = 0; index < members.size(); ++index) {
        const auto slot = ResolveFormationSlot(formation, index);
        plan.slots.push_back(slot);
        slot_positions.push_back(SlotToWorld(leader_pos, heading_yaw_deg_, slot));
    }
    plan.assigned_slots = MatchFormationSlots(members, slot_positions, previous_slots_);
    previous_slots_ = plan.assigned_slots;
    return plan;
}

} // namespace hksr::framework
