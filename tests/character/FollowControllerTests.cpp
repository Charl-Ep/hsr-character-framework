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
    if (!ok) {
        std::cerr << "FAIL: " << msg << "\n";
        throw std::runtime_error(msg);
    }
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

        // Stationary target below hysteresis band (4.4m): holds Run cleanly for RunStop (no awkward Walk stumble).
        in.target_position = {0.f, 0.f, 4.4f};
        for (int i = 0; i < 6; ++i) {
            d = ctrl.Tick(in);
            Check(d.gait == ExplorationGait::Run,
                  "stationary target below Run hysteresis should hold Run instead of stumbling into Walk");
        }

        // Jump to 10m -> Sprint with catch-up speed_ratio >= 1.0 (moving target so Sprint stays active).
        in.target_position = {0.f, 0.f, 10.f};
        d = ctrl.Tick(in);
        in.target_position = {0.f, 0.f, 10.35f}; // 7 m/s target motion
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Sprint && d.speed_ratio >= 1.0f, "10m moving target should select Sprint");

        // Arrive within stop_distance -> Stop, wait until braking motion and StandBy anim zone finish before TurnInPlace.
        in.self_position = {0.f, 0.f, 8.6f};
        in.self_yaw_degrees = 180.f; // facing away from target at z=10.35
        d = ctrl.Tick(in);
        Check(!d.moving && d.command == FollowCommandKind::Stop, "entering stop_distance should emit Stop");

        in.has_navigation = false;
        in.nav_state = ExplorationNavState::Ready;
        in.in_standby_anim_zone = false;
        in.active_motion = ExplorationGait::Walk; // braking animation still playing
        d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::None, "TurnInPlace should wait until braking motion finishes");

        in.active_motion = ExplorationGait::None;
        // Sprint braking guard holds TurnInPlace during coast lock (0.38s) AND while in_standby_anim_zone == false.
        for (int i = 0; i < 10; ++i) {
            d = ctrl.Tick(in);
            Check(d.command == FollowCommandKind::None,
                  "TurnInPlace should hold while braking coast or StandBy anim zone is not yet ready");
        }
        in.in_standby_anim_zone = true;
        d = ctrl.Tick(in);
        Check(d.command == FollowCommandKind::TurnInPlace && d.turn_direction.z > 0.9f,
              "entering StandBy anim zone facing away should emit TurnInPlace toward target");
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
        for (int i = 0; i < 3; ++i) {
            td = turn_ctrl.Tick(turn_in);
            Check(td.command == FollowCommandKind::None,
                  "formation MatchHeading TurnInPlace should wait for Walk braking settle window (0.18s)");
        }
        td = turn_ctrl.Tick(turn_in);
        Check(td.command == FollowCommandKind::TurnInPlace && td.turn_direction.x > 0.95f &&
                  std::abs(td.turn_direction.z) < 0.05f,
              "MatchHeading TurnInPlace should align to formation_heading + slot.yaw_offset_degrees");
    }

    // 9. Off-NavMesh behavior: do not prematurely block SubmitMove (the native navigation
    //    backend projects mild off-NavMesh starts back onto NavMesh), and still allow catch-up teleport beyond threshold.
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
              "mild off-NavMesh within teleport_distance should still submit Move so native navigation can walk back");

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

    // 10. Default follow distances (0.9 / 1.5 / 2.6 / 4.5 / 18.0) and Sprint-hold + target-aware gait policy.
    {
        const FollowDistances defaults;
        Check(std::abs(defaults.stop_distance - 0.9f) < 1e-4f && std::abs(defaults.walk_distance - 1.5f) < 1e-4f &&
                  std::abs(defaults.run_distance - 2.6f) < 1e-4f &&
                  std::abs(defaults.sprint_distance - 4.5f) < 1e-4f &&
                  std::abs(defaults.teleport_distance - 18.0f) < 1e-4f,
              "default FollowDistances should be 0.9 / 1.5 / 2.6 / 4.5 / 18.0");

        FollowController ctrl;
        FollowTickInput in;
        in.dt = 0.05f;
        in.self_position = {0.f, 0.f, 0.f};
        in.target_position = {0.f, 0.f, 1.4f};
        in.has_navigation = false;
        in.on_navmesh = true;
        in.nav_state = ExplorationNavState::Ready;
        auto d = ctrl.Tick(in);
        Check(!d.moving && d.command == FollowCommandKind::None, "within default 1.5m walk_distance should stay idle");

        // Crossing 1.5m starts Walk; upgrades to Run (2.6m) and Sprint (4.5m) are immediate.
        in.target_position = {0.f, 0.f, 1.8f};
        d = ctrl.Tick(in);
        Check(d.moving && d.gait == ExplorationGait::Walk, "1.8m should start Walk under default distances");

        in.has_navigation = true;
        in.target_position = {0.f, 0.f, 2.8f};
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Run, "crossing default 2.6m run_distance should upgrade immediately to Run");

        // Accompany a steadily walking target (1.8 m/s = 0.09m/tick) inside the Walk band (< 2.6 - 0.275 = 2.325m):
        // first establish steady 1.8 m/s walking velocity while staying in Run band (3.0m), then enter Walk band (2.0m).
        in.self_position = {0.f, 0.f, 0.f};
        in.target_position = {0.f, 0.f, 3.0f};
        for (int i = 0; i < 12; ++i) {
            in.target_position.z += 0.09f;
            in.self_position.z = in.target_position.z - 3.0f;
            d = ctrl.Tick(in);
        }
        in.self_position.z = in.target_position.z - 2.0f; // 2.0m inside Walk band
        for (int i = 0; i < 4; ++i) {
            in.target_position.z += 0.09f;
            in.self_position.z += 0.09f;
            d = ctrl.Tick(in);
            Check(d.gait == ExplorationGait::Run, "Run -> Walk should hold during 0.25s walking debounce");
        }
        in.target_position.z += 0.09f;
        in.self_position.z += 0.09f;
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Walk, "accompanying a walking target for 0.25s should downshift to Walk");

        // Upgrade to Sprint at 5.0m with a running target (5.0 m/s = 0.25m/tick).
        in.target_position = {0.f, 0.f, 20.0f};
        in.self_position = {0.f, 0.f, 15.0f};
        d = ctrl.Tick(in);
        in.target_position.z += 0.25f;
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Sprint, "crossing default 4.5m sprint_distance should upgrade immediately to Sprint");

        // Smooth Sprint -> Run downshift when closing on a steadily running target (< 4.5 - 0.475 = 4.025m): 0.25s delay.
        in.self_position.z = in.target_position.z - 3.6f;
        for (int i = 0; i < 4; ++i) {
            in.target_position.z += 0.25f;
            in.self_position.z += 0.25f;
            d = ctrl.Tick(in);
            Check(d.gait == ExplorationGait::Sprint, "Sprint -> Run on moving target should hold during 0.25s delay");
        }
        in.target_position.z += 0.25f;
        in.self_position.z += 0.25f;
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Run, "0.25s inside Run zone on moving target should step Sprint down cleanly to Run");

        // Re-enter Sprint (5.0m), then target stops: follower holds Sprint through Run band so it enters FastRunStop!
        in.self_position.z = in.target_position.z - 5.0f;
        in.target_position.z += 0.25f;
        d = ctrl.Tick(in);
        Check(d.gait == ExplorationGait::Sprint, "re-entering Sprint zone should upgrade immediately");
        // Target stops while follower is at 3.5m (< 4.025m): holds Sprint so FastRunStop will play at braking line!
        in.self_position.z = in.target_position.z - 3.5f;
        for (int i = 0; i < 6; ++i) {
            d = ctrl.Tick(in);
            Check(d.moving && d.gait == ExplorationGait::Sprint,
                  "approaching a stopped target should hold Sprint so FastRunStop triggers cleanly");
        }

        // Entering stop_distance (<= 0.9m) stops immediately from Sprint (playing FastRunStop).
        in.self_position.z = in.target_position.z - 0.8f;
        d = ctrl.Tick(in);
        Check(!d.moving && d.command == FollowCommandKind::Stop,
              "entering default 0.9m stop_distance should Stop immediately");
    }

    // 11. Post-stop braking protection, velocity-adaptive braking lead, and target-stop lookahead cutoff.
    {
        // 11a. Mid-brake overshoot in formation must NOT interrupt emergency stop with SubmitMove or TurnInPlace
        //      even though native get_MotionFlag() drops to None immediately on Stop.
        FollowController ctrl;
        FollowTickInput in;
        in.dt = 0.05f;
        in.in_formation = true;
        in.formation_heading_yaw_degrees = 0.f;
        in.formation_facing = FormationFacing::MatchHeading;
        in.slot = {-1.2f, -0.4f, 0.f}; // slot at (-1.2, 0, -0.4)
        in.target_position = {0.f, 0.f, 0.f};
        in.self_position = {-1.2f, 0.f, -3.4f}; // 3.0m behind slot -> Run
        in.has_navigation = false;
        in.on_navmesh = true;
        in.nav_state = ExplorationNavState::Ready;
        auto d = ctrl.Tick(in);
        Check(d.moving && d.gait == ExplorationGait::Run, "3.0m behind formation slot should start Run");

        // Arrive within formation stop_threshold (0.264m) -> Stop immediately.
        in.has_navigation = true;
        in.self_position = {-1.2f, 0.f, -0.60f}; // jump > 2.5m resets self_vel; 0.20m from slot -> Stop
        d = ctrl.Tick(in);
        Check(!d.moving && d.command == FollowCommandKind::Stop, "entering formation stop_threshold should Stop");

        // Simulate native RunStop root-motion coast sliding past the slot by 0.65m (> 0.55m start_threshold)
        // with active_motion == None (as observed on HSR AdventureCharacterController.get_MotionFlag).
        in.has_navigation = false;
        in.active_motion = ExplorationGait::None;
        in.self_yaw_degrees = 45.f;
        const float coast_z[] = {-0.25f, 0.05f, 0.20f, 0.25f}; // slides to +0.65m past slot (-0.40)
        for (float z : coast_z) {
            in.self_position = {-1.2f, 0.f, z};
            d = ctrl.Tick(in);
            Check(!d.moving && d.command == FollowCommandKind::None,
                  "active braking coast must not be interrupted by SubmitMove or TurnInPlace");
        }

        // If the target itself moves away (> 0.65m), braking guard cancels immediately so follower resumes chasing.
        in.target_position = {0.f, 0.f, 1.5f};
        d = ctrl.Tick(in);
        Check(d.moving && d.command == FollowCommandKind::SubmitMove,
              "target moving away during brake guard should resume SubmitMove immediately");

        // 11b. Velocity-adaptive braking lead triggers Stop early when approaching a stationary target at Run speed,
        //      preventing overshoot past the 0.9m stop line, while NOT braking early while the target is still running.
        FollowController lead_ctrl;
        FollowTickInput lin;
        lin.dt = 0.05f;
        lin.target_position = {0.f, 0.f, 10.f};
        lin.self_position = {0.f, 0.f, 5.0f}; // 5m away -> Run
        lin.has_navigation = false;
        lin.on_navmesh = true;
        lin.nav_state = ExplorationNavState::Ready;
        auto ld = lead_ctrl.Tick(lin);
        Check(ld.moving && ld.command == FollowCommandKind::SubmitMove, "should start chasing target");

        // Advance smoothly at 4.5 m/s (0.225m per 0.05s tick) while target is ALSO moving at 4.5 m/s:
        // distance stays 1.5m (< 0.9 + 0.75 = 1.65m) but target is moving steadily, so must NOT trigger braking Stop!
        lin.has_navigation = true;
        lin.self_position = {0.f, 0.f, 8.5f};
        lin.target_position = {0.f, 0.f, 10.0f};
        for (int i = 0; i < 6; ++i) {
            lin.self_position.z += 0.225f;
            lin.target_position.z += 0.225f;
            ld = lead_ctrl.Tick(lin);
            Check(ld.moving && ld.command != FollowCommandKind::Stop,
                  "must not trigger braking lead Stop while target is actively moving");
        }

        // Now target stops dead while follower continues closing at 4.5 m/s:
        // braking lead triggers Stop around ~1.28m (<= 0.9 + ~0.75m)!
        lin.self_position.z += 0.225f;
        ld = lead_ctrl.Tick(lin);
        Check(!ld.moving && ld.command == FollowCommandKind::Stop,
              "approaching a newly stopped target at Run speed should trigger braking-lead Stop before overshooting");

        // 11c. Target stop immediately suppresses lookahead on SubmitMove (even when still far enough to keep moving).
        FollowController la_ctrl;
        FollowTickInput la;
        la.dt = 0.05f;
        la.self_position = {0.f, 0.f, 0.f};
        la.target_position = {0.f, 0.f, 5.0f};
        la.has_navigation = false;
        la.on_navmesh = true;
        la.nav_state = ExplorationNavState::Ready;
        la_ctrl.Tick(la);
        la.has_navigation = true;
        for (int i = 0; i < 6; ++i) {
            la.target_position.z += 0.30f; // 6 m/s
            la_ctrl.Tick(la);
        }
        const float stopped_z = la.target_position.z;
        // Target stops: the very next SubmitMove destination must snap to stopped_z (not pushed +1.2m ahead).
        la.has_navigation = false;
        FollowTickDecision la_d;
        for (int i = 0; i < 6; ++i) {
            la_d = la_ctrl.Tick(la);
            if (la_d.command == FollowCommandKind::SubmitMove)
                break;
        }
        Check(la_d.command == FollowCommandKind::SubmitMove && std::abs(la_d.destination.z - stopped_z) < 0.05f,
              "stopping target should immediately cancel forward lookahead on SubmitMove");

        // 11d. Player decelerating from Sprint (realistic FastRunStop coast, raw_target_speed > 0.25 m/s):
        //      follower closing at 7.4 m/s in Sprint triggers net-lead Stop BEFORE overshooting!
        FollowController sp_ctrl;
        FollowTickInput sp;
        sp.dt = 0.05f;
        sp.distances = {0.9f, 1.4f, 1.9f, 2.3f, 18.0f};
        sp.self_position = {0.f, 0.f, 0.f};
        sp.target_position = {0.f, 0.f, 2.5f};
        sp.has_navigation = false;
        sp.on_navmesh = true;
        sp.nav_state = ExplorationNavState::Ready;
        auto spd = sp_ctrl.Tick(sp);
        Check(spd.moving && spd.gait == ExplorationGait::Sprint, "2.5m >= 2.3m sprint_distance should enter Sprint");
        sp.has_navigation = true;
        for (int i = 0; i < 6; ++i) {
            sp.self_position.z += 0.37f;   // 7.4 m/s
            sp.target_position.z += 0.37f; // 7.4 m/s
            spd = sp_ctrl.Tick(sp);
            Check(spd.moving && spd.gait == ExplorationGait::Sprint, "matching 7.4 m/s Sprint should hold Sprint");
        }
        // Player begins FastRunStop deceleration (7.4 -> 3.0 m/s = 0.15m/tick, still > 0.25 m/s!):
        // self_coast ~2.05m - 0.70 * target_coast(~0.44m) = ~1.74m -> eff_stop ~2.64m >= 2.28m -> Stop immediately!
        sp.self_position.z += 0.37f;
        sp.target_position.z += 0.15f;
        spd = sp_ctrl.Tick(sp);
        Check(!spd.moving && spd.command == FollowCommandKind::Stop,
              "Sprint follower closing on a decelerating player should trigger net-lead Stop before overshooting");

        // 11e. Overshoot / pass-by early abort: when target is behind self_yaw within overshoot radius while slow.
        FollowController ov_ctrl;
        FollowTickInput ov;
        ov.dt = 0.05f;
        ov.self_position = {0.f, 0.f, 0.f};
        ov.target_position = {0.f, 0.f, 3.0f};
        ov.self_yaw_degrees = 0.f; // facing +Z
        ov.has_navigation = false;
        ov.on_navmesh = true;
        ov.nav_state = ExplorationNavState::Ready;
        auto ovd = ov_ctrl.Tick(ov);
        Check(ovd.moving, "should start moving toward target");
        ov.has_navigation = true;
        // Follower passed slightly ahead of stationary target (target is at z=3.0, self is at z=4.05, facing +Z):
        // dist = 1.05m > 0.9m stop_distance, but < 1.25m overshoot radius and Dot(fwd, to_goal) < 0 -> Stop!
        ov.self_position = {0.f, 0.f, 4.05f};
        ovd = ov_ctrl.Tick(ov);
        Check(!ovd.moving && ovd.command == FollowCommandKind::Stop,
              "passing behind facing direction within overshoot radius of stationary target should Stop immediately");

        // 11f. Stationary anti-bounce hysteresis: after settling from a Stop, a slight distance slightly past
        //      start_threshold (1.65m > 1.50m but <= 1.90m) does NOT trigger a walk-back while target stays still,
        //      yet resumes immediately once the target actually moves away.
        ov.has_navigation = false;
        ov.active_motion = ExplorationGait::None;
        // Settle through the braking guard (0.26s -> 6 ticks).
        for (int i = 0; i < 6; ++i)
            ovd = ov_ctrl.Tick(ov);
        // Simulate resting at 1.65m (> 1.50m walk_distance, <= 1.50 + 0.40 = 1.90m anti-bounce buffer):
        ov.self_position = {0.f, 0.f, 4.65f}; // 1.65m from target at z=3.0
        ovd = ov_ctrl.Tick(ov);
        Check(!ovd.moving && ovd.command != FollowCommandKind::SubmitMove,
              "stationary anti-bounce buffer should suppress post-stop walk-back within +0.40m");
        // Now the target moves away -> target_speed > 0.35 m/s cancels the anti-bounce buffer and resumes immediately!
        ov.target_position = {0.f, 0.f, 2.85f}; // -3.0 m/s -> dist = 1.80m > 1.50m
        ovd = ov_ctrl.Tick(ov);
        Check(ovd.moving && ovd.command == FollowCommandKind::SubmitMove,
              "moving target should bypass stationary anti-bounce buffer and resume immediately");

        // 11g. Body-accurate movement profiles: a Lady follower (3.98m baked FastRunStop) stops earlier than a
        //      Boy follower (2.47m baked FastRunStop) at identical 7.5 m/s Sprint speed & 2.6m distance to slot,
        //      and a single zero-delta 60 FPS render frame while moving does not wipe Sprint velocity estimation.
        auto make_body_sim = [](float sprint_stop) {
            FollowController ctrl;
            FollowTickInput in;
            in.dt = 1.f / 60.f;
            in.distances = {0.9f, 1.5f, 2.2f, 2.5f, 18.0f};
            in.in_formation = true;
            in.formation_heading_yaw_degrees = 0.f;
            in.slot = {-1.2f, -0.4f, 0.f};
            in.self_profile = {true, 0.95f, 5.11f, 7.50f, 0.35f, 1.15f, sprint_stop};
            in.target_profile = {true, 0.95f, 5.11f, 7.50f, 0.35f, 1.15f, 2.47f};
            in.self_position = {-1.2f, 0.f, -3.1f}; // 2.7m behind slot -> Sprint
            in.target_position = {0.f, 0.f, 0.f};
            in.has_navigation = false;
            in.on_navmesh = true;
            in.nav_state = ExplorationNavState::Ready;
            ctrl.Tick(in);
            in.has_navigation = true;
            // Warm up at 7.5 m/s (0.125m per 60 FPS frame) holding 2.7m separation in Sprint.
            for (int i = 0; i < 20; ++i) {
                in.self_position.z += 0.125f;
                in.target_position.z += 0.125f;
                ctrl.Tick(in);
            }
            // Inject a single duplicate/zero-delta 60 FPS self frame (must NOT wipe self_velocity_ while moving!).
            in.target_position.z += 0.125f;
            ctrl.Tick(in);
            // Next frame: self resumes 7.5 m/s (2.7m behind slot), target stops dead!
            // With non-destructive EMA (~6.25 m/s closing):
            //   Lady coast = 3.98 * 0.92 * (6.25/7.50) = ~3.05m >= 2.70m -> Stop immediately!
            //   Boy  coast = 2.47 * 0.92 * (6.25/7.50) = ~1.89m <  2.70m -> keeps Sprint!
            in.self_position.z += 0.125f;
            return ctrl.Tick(in);
        };
        const auto lady_d = make_body_sim(3.98f);
        const auto boy_d = make_body_sim(2.47f);
        Check(!lady_d.moving && lady_d.command == FollowCommandKind::Stop,
              "Lady profile (3.98m FastRunStop) should trigger Sprint early Stop at 2.7m");
        Check(boy_d.moving && boy_d.gait == ExplorationGait::Sprint,
              "Boy profile (2.47m FastRunStop) should still hold Sprint at 2.7m");
    }

    std::cout << "FollowController & FollowFormation unit tests passed.\n";
    return 0;
}
