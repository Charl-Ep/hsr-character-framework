#include <hksr/framework/character/FollowController.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace hksr::framework;
using hksr::api::ExplorationGait;
using hksr::api::ExplorationNavState;
using hksr::api::Position3;

void Check(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}

FollowTickInput BaseInput() {
    FollowTickInput in;
    in.dt = 0.05f;
    in.distances = {2.0f, 2.8f, 5.0f, 9.0f, 18.0f};
    in.self_position = {0.f, 0.f, 0.f};
    in.self_yaw_degrees = 0.f;
    in.target_position = {0.f, 0.f, 0.f};
    in.target_yaw_degrees = 0.f;
    in.has_navigation = false;
    in.on_navmesh = true;
    in.nav_state = ExplorationNavState::Ready;
    return in;
}
} // namespace

int main() {
    // 1. Stationary within walk_distance stays idle; stepping past walk_distance starts Walk.
    {
        FollowController ctrl;
        auto in = BaseInput();
        in.target_position = {0.f, 0.f, 2.5f};
        auto d = ctrl.Tick(in);
        Check(!d.moving && d.command == FollowCommandKind::None, "within walk_distance should stay idle");

        in.target_position = {0.f, 0.f, 3.2f};
        d = ctrl.Tick(in);
        Check(d.moving && d.command == FollowCommandKind::SubmitMove && !d.update_existing &&
                  d.gait == ExplorationGait::Walk,
              "crossing walk_distance should submit initial Walk move");
    }

    // 2. Hysteresis across Walk -> Run -> Sprint and back down prevents oscillation at thresholds.
    {
        FollowController ctrl;
        auto in = BaseInput();
        in.target_position = {0.f, 0.f, 3.5f};
        auto d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Walk, "initial gait should be Walk");

        in.has_navigation = true;
        in.target_position = {0.f, 0.f, 5.2f};
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Run, "crossing run_distance should upgrade to Run");

        // Drop slightly below 5.0m (4.85m) stays Run due to hysteresis!
        in.target_position = {0.f, 0.f, 4.85f};
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Run, "hysteresis should hold Run at 4.85m");

        // Drop well below hysteresis band (4.4m) downgrades to Walk.
        in.target_position = {0.f, 0.f, 4.4f};
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Walk, "dropping past hysteresis should downgrade to Walk");

        // Jump to 10m -> Sprint with catch-up speed_ratio > 1.0.
        in.target_position = {0.f, 0.f, 10.f};
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Sprint && d.speed_ratio > 1.05f, "10m should select Sprint with catch-up");

        // Arrive within stop_distance -> Stop, wait until braking motion finishes before turning in place.
        in.self_position = {0.f, 0.f, 8.2f};
        in.self_yaw_degrees = 180.f; // facing away from target at z=10
        d = ctrl.Tick(in);
        Check(!d.moving && d.command == FollowCommandKind::Stop, "entering stop_distance should emit Stop");

        in.has_navigation = false;
        in.nav_state = ExplorationNavState::Ready;
        in.active_motion = ExplorationGait::Walk; // braking animation still playing
        d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::None, "TurnInPlace should wait until braking motion finishes");

        in.active_motion = ExplorationGait::None;
        d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::TurnInPlace && d.turn_direction.z > 0.9f,
              "settled stop facing away should emit TurnInPlace toward target");
    }

    // 3. Teleport gate respects allow_teleport and no_teleport_in_camera, and samples NavMesh.
    {
        FollowController ctrl;
        auto in = BaseInput();
        in.target_position = {0.f, 0.f, 25.f};
        in.policy.allow_teleport = true;
        in.policy.no_teleport_in_camera = true;
        in.in_camera = [](Position3) { return true; }; // visible -> block teleport
        auto d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::SubmitMove && d.gait == ExplorationGait::Sprint,
              "no_teleport_in_camera should block teleport when visible");

        in.in_camera = [](Position3) { return false; }; // off-screen -> allow teleport
        bool sampled = false;
        in.sample_navmesh = [&](Position3 p, float) {
            sampled = true;
            return Position3{p.x, p.y + 0.5f, p.z};
        };
        d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::Teleport && sampled && std::abs(d.destination.y - 0.5f) < 1e-4f,
              "off-screen beyond teleport_distance should emit NavMesh-sampled Teleport");
    }

    // 4. Phase 2 formation slot offset transforms cleanly with target yaw.
    {
        FollowController ctrl;
        auto in = BaseInput();
        in.target_position = {10.f, 0.f, 10.f};
        in.target_yaw_degrees = 90.f; // facing +X, so right is -Z
        in.slot = {2.f, -3.f};        // 2m right (-Z), 3m behind (-X) -> world (7, 0, 8)
        in.self_position = {0.f, 0.f, 0.f};
        const auto d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::SubmitMove && std::abs(d.destination.x - 7.f) < 0.05f &&
                  std::abs(d.destination.z - 8.f) < 0.05f,
              "formation slot offset should rotate by target yaw");
    }

    // 5. Built-in formations, validation, normalization, and JSON codec round-trip.
    {
        auto lib = DefaultFollowFormationLibrary();
        Check(lib.active_formation_id.empty() && lib.formations.size() == 4,
              "default library should be Free with 4 built-in presets");
        Check(FindBuiltinFollowFormation("column").has_value() && FindBuiltinFollowFormation("row").has_value() &&
                  FindBuiltinFollowFormation("triangle").has_value() && FindBuiltinFollowFormation("escort").has_value(),
              "all 4 built-in formations should be findable by id");

        FollowFormation custom;
        custom.id = "my-v";
        custom.name = "My V Formation";
        custom.builtin = false;
        custom.facing = FormationFacing::MatchHeading;
        custom.rotate_on_idle_turn = true;
        custom.slots = {{-1.5f, -1.2f, -15.f}, {1.5f, -1.2f, 15.f}};
        lib.formations.push_back(custom);
        lib.active_formation_id = "my-v";
        ValidateFollowFormationLibrary(lib);

        const std::string encoded = EncodeFollowFormations(lib);
        const auto decoded = DecodeFollowFormations(encoded);
        Check(decoded == lib, "formation library JSON round-trip should preserve all fields");
        const auto* roundtripped = FindFollowFormation(decoded, "my-v");
        Check(roundtripped != nullptr && roundtripped->rotate_on_idle_turn &&
                  roundtripped->slots.size() == 2 && std::abs(roundtripped->slots[0].yaw_offset_degrees + 15.f) < 1e-4f,
              "custom formation flags and slot yaw offsets should survive JSON round-trip");
        const auto legacy = DecodeFollowFormations(R"({
            "format": "hksr.follow-formations", "version": 1, "active_formation_id": "custom",
            "formations": [{"id": "custom", "name": "Custom", "allow_mirror_flip": false,
                            "slots": [{"x": -2, "z": -1, "yaw": 25}]}]
        })");
        Check(legacy.active_formation_id == "custom" &&
                  FindFollowFormation(legacy, "custom")->slots.front() == FormationSlot{-2.f, -1.f, 25.f} &&
                  EncodeFollowFormations(legacy).find("allow_mirror_flip") == std::string::npos,
              "legacy formations should load without retaining the mirror flag");

        // Normalization always restores missing built-ins and clears dangling active_formation_id.
        FollowFormationLibrary partial;
        partial.active_formation_id = "nonexistent";
        partial.formations.push_back(custom);
        const auto normalized = NormalizeFollowFormationLibrary(partial);
        Check(normalized.active_formation_id.empty() && normalized.formations.size() == 5 &&
                  FindFollowFormation(normalized, "my-v") != nullptr,
              "normalization should restore built-ins, preserve customs, and clear missing active id");
    }

    // 6. Match the occupied prefix globally, including membership changes and missing poses.
    {
        const auto triangle = *FindBuiltinFollowFormation("triangle");
        const auto overflow = ResolveFormationSlot(triangle, triangle.slots.size());
        const auto tail = triangle.slots.back();
        Check(overflow.longitudinal_z < tail.longitudinal_z - 0.5f,
              "overflow slot should extrapolate further back rather than stacking on the tail slot");

        FollowFormation formation;
        formation.id = "test";
        formation.slots = {{0.f, 0.f, 20.f}, {4.f, 0.f, -35.f}, {12.f, 0.f, 0.f}};
        FormationHeadingTracker tracker;
        const FormationMemberInput first{1, Position3{1.5f, 0.f, 0.f}};
        const FormationMemberInput second{2, Position3{-2.f, 0.f, 0.f}};
        const FormationMemberInput third{3, Position3{12.f, 0.f, 0.f}};
        const auto update = [&](std::vector<FormationMemberInput> members) {
            return tracker.Update(0.05f, {}, 0.f, formation, members);
        };

        auto plan = update({second, first});
        Check(plan.slots.size() == 2 && plan.assigned_slots.at(2) == 0 && plan.assigned_slots.at(1) == 1 &&
                  plan.slots[1].yaw_offset_degrees == -35.f,
              "matching should minimize total travel within the prefix, even when the closest pair is different");
        plan = update({third, first, second});
        Check(plan.slots.size() == 3 && plan.assigned_slots.at(3) == 2, "joining should open the next slot");
        plan = update({first, third});
        Check(plan.slots.size() == 2 && plan.assigned_slots.at(1) == 0 && plan.assigned_slots.at(3) == 1,
              "leaving should close the last slot and keep the prefix filled");
        plan = update({third});
        Check(plan.slots.size() == 1 && plan.assigned_slots.at(3) == 0,
              "a lone follower should take the first slot even when a later slot is closer");

        tracker.Reset();
        plan = update({{3, Position3{4.f, 0.f, 0.f}}, {1, third.position}, {2, Position3{0.f, 0.f, 0.f}}});
        Check(plan.assigned_slots.at(2) == 0 && plan.assigned_slots.at(3) == 1 && plan.assigned_slots.at(1) == 2,
              "three followers should be able to fill the slots in any proximity order");

        tracker.Reset();
        plan = update({{1, std::nullopt}, {2, Position3{4.f, 0.f, 0.f}}});
        Check(plan.assigned_slots.at(2) == 1 && plan.assigned_slots.at(1) == 0,
              "a missing pose should leave the closest slot available to the measured follower");
    }

    // 7. Smooth heading and reassignment when it saves travel after a turn.
    {
        auto triangle = *FindBuiltinFollowFormation("triangle");
        triangle.rotate_on_idle_turn = false;

        FormationHeadingTracker tracker;
        std::vector<FormationMemberInput> members = {
            {1, Position3{-1.2f, 0.f, -1.4f}},
            {2, Position3{1.2f, 0.f, -1.4f}},
        };
        // Initialize facing +Z (0 deg).
        auto plan = tracker.Update(0.05f, {0.f, 0.f, 0.f}, 0.f, triangle, members);
        Check(std::abs(plan.reference_yaw_degrees) < 1e-3f, "initial heading should match leader");

        // H1: leader turns in place by 120 deg without moving -> heading holds steady!
        for (int i = 0; i < 10; ++i)
            plan = tracker.Update(0.05f, {0.f, 0.f, 0.f}, 120.f, triangle, members);
        Check(std::abs(plan.reference_yaw_degrees) < 1.0f,
              "H1 default (rotate_on_idle_turn=false) should hold formation heading steady on idle turn");

        // Enable rotate_on_idle_turn -> heading smoothly rotates toward 120 deg.
        triangle.rotate_on_idle_turn = true;
        for (int i = 0; i < 40; ++i)
            plan = tracker.Update(0.05f, {0.f, 0.f, 0.f}, 120.f, triangle, members);
        Check(std::abs(plan.reference_yaw_degrees - 120.f) < 5.0f,
              "rotate_on_idle_turn=true should rotate formation heading toward leader yaw");

        const auto row = *FindBuiltinFollowFormation("row");
        FormationHeadingTracker turn_tracker;
        Position3 leader{0.f, 0.f, 0.f};
        plan = turn_tracker.Update(0.05f, leader, 0.f, row, members);
        Check(plan.assigned_slots.at(1) == 0 && plan.assigned_slots.at(2) == 1,
              "the initial assignment should match the followers' sides");

        const std::vector<FormationMemberInput> near_tie = {
            {2, Position3{-0.04f, 0.f, -1.2f}},
            {1, Position3{0.04f, 0.f, -1.2f}},
        };
        plan = turn_tracker.Update(0.05f, leader, 0.f, row, near_tie);
        Check(plan.assigned_slots.at(1) == 0 && plan.assigned_slots.at(2) == 1,
              "near ties should retain the current assignments");

        // Walk steadily along -Z (180 deg) while followers remain on their original X sides.
        for (int i = 0; i < 40; ++i) {
            leader.z -= 0.25f;
            plan = turn_tracker.Update(0.05f, leader, 180.f, row, members);
        }
        Check(std::abs(std::abs(plan.reference_yaw_degrees) - 180.f) < 10.f,
              "heading should smoothly turn to 180 deg when walking along -Z");
        Check(plan.assigned_slots.at(1) == 1 && plan.assigned_slots.at(2) == 0 && plan.slots[0] == row.slots[0],
              "turning around should allow a slot swap with the original formation geometry");
    }

    // 8. Pet-style follow polish: narrow-terrain NavMesh slot contraction, soft peer separation,
    //    and formation-aware teleport & MatchHeading TurnInPlace.
    {
        // 8a. Narrow-terrain contraction: NavMesh only exists within |x| <= 1.6m.
        // Leader at (0,0,0) facing +Z; slot wants x=+3.0, z=-1.0 -> 1.0x (x=3.0) off mesh, 0.7x (x=2.1) off mesh,
        // 0.4x (x=1.2) on mesh!
        FollowController ctrl;
        auto in = BaseInput();
        in.in_formation = true;
        in.formation_heading_yaw_degrees = 0.f;
        in.formation_facing = FormationFacing::MatchHeading;
        in.slot = {3.0f, -1.0f, 30.f};
        in.self_position = {0.f, 0.f, -5.f};
        in.sample_navmesh = [](Position3 p, float) -> std::optional<Position3> {
            if (std::abs(p.x) <= 1.6f)
                return p;
            return std::nullopt;
        };
        auto d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::SubmitMove && std::abs(d.destination.x - 1.2f) < 0.05f &&
                  std::abs(d.destination.z + 0.4f) < 0.05f,
              "narrow corridor should contract formation slot to 0.4x on NavMesh");

        // 8b. Soft peer separation pushes goal away from an overlapping peer follower.
        FollowController sep_ctrl;
        auto sep_in = BaseInput();
        sep_in.in_formation = true;
        sep_in.formation_heading_yaw_degrees = 0.f;
        sep_in.slot = {0.f, -1.5f, 0.f};
        sep_in.self_position = {0.f, 0.f, -5.f};
        sep_in.peer_positions = {{0.2f, 0.f, -1.5f}}; // 0.2m to the right of our goal (0, -1.5)
        const auto sep_d = sep_ctrl.Tick(sep_in);
        Check(sep_d.command == FollowCommandKind::SubmitMove && sep_d.destination.x < -0.5f,
              "soft peer separation should nudge goal away from nearby peer follower");

        // 8c. Formation MatchHeading TurnInPlace aligns to formation_heading + slot.yaw_offset_degrees.
        FollowController turn_ctrl;
        auto turn_in = BaseInput();
        turn_in.in_formation = true;
        turn_in.formation_heading_yaw_degrees = 0.f;
        turn_in.formation_facing = FormationFacing::MatchHeading;
        turn_in.slot = {1.2f, -1.4f, 90.f}; // desired yaw = +90 deg (+X)
        turn_in.self_position = {1.2f, 0.f, -3.5f};
        auto td = turn_ctrl.Tick(turn_in); // starts moving toward slot (1.2, -1.4)
        Check(td.moving && td.command == FollowCommandKind::SubmitMove, "should move to formation slot");

        turn_in.self_position = {1.2f, 0.f, -1.45f}; // arrived within formation stop_threshold
        turn_in.self_yaw_degrees = 0.f;              // facing +Z instead of desired +90 deg (+X)
        td = turn_ctrl.Tick(turn_in);
        Check(!td.moving && td.command == FollowCommandKind::Stop, "arriving at slot should Stop");

        turn_in.has_navigation = false;
        turn_in.active_motion = ExplorationGait::None;
        td = turn_ctrl.Tick(turn_in);
        Check(td.command == FollowCommandKind::TurnInPlace && td.turn_direction.x > 0.95f &&
                  std::abs(td.turn_direction.z) < 0.05f,
              "MatchHeading TurnInPlace should align to formation_heading + slot.yaw_offset_degrees");
    }

    // 9. Off-NavMesh behavior: do not prematurely block SubmitMove (native JNJEJKGFBAP projects
    //    mild off-NavMesh starts back onto NavMesh), and still allow catch-up teleport beyond threshold.
    {
        FollowController ctrl;
        auto in = BaseInput();
        in.on_navmesh = false;
        in.self_position = {0.f, 0.f, 0.f};
        in.target_position = {0.f, 0.f, 6.f}; // within 18m teleport_distance
        in.policy.allow_teleport = true;
        in.policy.no_teleport_in_camera = true;
        in.in_camera = [](Position3) { return false; };
        auto d = ctrl.Tick(in);
        Check(d.moving && d.command == FollowCommandKind::SubmitMove && d.gait == ExplorationGait::Run,
              "mild off-NavMesh within teleport_distance should still submit Move so native MAIKHENILFF can walk back");

        // Target moves past teleport_distance while follower is off-NavMesh and visible -> teleport blocked, falls back to Sprint move.
        in.target_position = {0.f, 0.f, 22.f};
        in.in_camera = [](Position3) { return true; };
        d = ctrl.Tick(in);
        Check(d.moving && d.command == FollowCommandKind::SubmitMove && d.gait == ExplorationGait::Sprint,
              "off-NavMesh beyond teleport_distance while visible should stay on Sprint move without teleport");

        // Off-screen beyond teleport_distance -> catch-up Teleport fires even while off-NavMesh!
        in.in_camera = [](Position3) { return false; };
        bool sampled = false;
        in.sample_navmesh = [&](Position3 p, float) {
            sampled = true;
            return p;
        };
        d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::Teleport && sampled && d.destination.z > 18.f,
              "off-NavMesh beyond teleport_distance off-screen should emit catch-up Teleport");
    }

    std::cout << "FollowController & FollowFormation unit tests passed.\n";
    return 0;
}
