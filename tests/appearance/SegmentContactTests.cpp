#include <hksr/model/SegmentContact.hpp>
#include <cmath>
#include <stdexcept>

using namespace hksr;

void TestSegmentContact() {
    api::SegmentContactInput input;
    input.basis = "Root/Spine";
    input.chains = {{"A", {1, 0, 0}}, {"B", {0, 0, 1}}, {"C", {-1, 0, 0}}};
    input.colliders = {"leg"};
    api::ArtSecondaryMotionInput rig;
    for (const auto& chain : input.chains) {
        const auto root = input.basis + "/" + chain.id;
        rig.chains.push_back({chain.id, root, {}});
        rig.bones.push_back({root, root + "/tip", chain.id, api::SecondaryMotionTag::Cloth});
    }
    rig.colliders.push_back({"leg", {}, "Root/Leg", {}, {}, .2f, 0.f});
    auto binding = api::PrepareSegmentContact(input, rig);
    const auto check = [](bool valid) {
        if (!valid)
            throw std::runtime_error("segment contact frame validation failed");
    };
    check(binding.targets.size() == 8 && binding.targets[6].path == input.basis && binding.targets[7].matrix);
    std::vector<api::SpringPose> poses(binding.targets.size());
    for (auto& pose : poses) {
        pose.rotation = {0, 0, 0, 1};
        pose.matrix = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    }
    poses[0].position = {1, 1, 0};
    poses[1].position = {1, 0, 0};
    poses[2].position = {0, 1, 1};
    poses[3].position = {0, 0, 1};
    poses[4].position = {-1, 1, 0};
    poses[5].position = {-1, 0, 0};
    poses[7].position = {3, .5f, 0};
    std::vector<api::SpringRotationWrite> writes;
    binding.update(poses, writes);
    check(writes.empty());
    poses[7].position = {1.05f, .5f, 0};
    binding.update(poses, writes);
    check(writes.size() == 3 && writes.front().target == 0);
    const auto& turn = writes.front().local_rotation;
    check(std::abs(turn[0]) + std::abs(turn[1]) + std::abs(turn[2]) > .001f);
    for (const auto& write : writes) {
        check(write.target < 6 && write.target % 2 == 0);
        float norm = 0;
        for (const auto value : write.local_rotation)
            norm += value * value;
        check(std::abs(norm - 1) < .0002f);
    }

    // Open strip (closed = false): no phantom closing wall between C and A, while trailing edge C is protected.
    {
        api::SegmentContactInput open_input = input;
        open_input.closed = false;
        open_input.smoothing = 0.f;
        auto open_binding = api::PrepareSegmentContact(open_input, rig);
        check(static_cast<bool>(open_binding.reset));

        auto closed_stateless = input;
        closed_stateless.smoothing = 0.f;
        auto closed_binding = api::PrepareSegmentContact(closed_stateless, rig);

        std::vector<api::SpringPose> p = poses;
        // Midpoint of the C-A chord (0, 0.5, 0): intersects closed ring, misses open strip A-B-C.
        p[7].position = {0.f, .5f, 0.f};
        std::vector<api::SpringRotationWrite> closed_writes, open_writes;
        closed_binding.update(p, closed_writes);
        open_binding.update(p, open_writes);
        check(!closed_writes.empty());
        check(open_writes.empty());

        // Trailing chain C's vertical segment (-1, 0..1, 0) must still be protected in open-strip mode.
        p[7].position = {-1.05f, .5f, 0.f};
        open_binding.update(p, open_writes);
        check(!open_writes.empty());
        bool touched_c = false;
        for (const auto& w : open_writes)
            if (w.target == 4)
                touched_c = std::abs(w.local_rotation[0]) + std::abs(w.local_rotation[1]) + std::abs(w.local_rotation[2]) > .001f;
        check(touched_c);
    }

    // Temporal smoothing & explicit reset(): smoothed recovery retains damped deflection when collider
    // retreats, while reset() clears temporal history immediately (preventing post-teleport drag).
    {
        api::SegmentContactInput stateless_in = input;
        stateless_in.smoothing = 0.f;
        stateless_in.drape = 0.f;
        auto stateless = api::PrepareSegmentContact(stateless_in, rig);

        api::SegmentContactInput smooth_in = input;
        smooth_in.smoothing = 0.90f;
        smooth_in.drape = 0.f;
        auto smoothed = api::PrepareSegmentContact(smooth_in, rig);
        check(static_cast<bool>(smoothed.reset));

        std::vector<api::SpringPose> rest_poses = poses;
        rest_poses[7].position = {3.f, .5f, 0.f};
        std::vector<api::SpringPose> hit_poses = poses;
        hit_poses[7].position = {1.05f, .5f, 0.f};

        std::vector<api::SpringRotationWrite> w_stateless, w_hit, w_recover, w_reset;
        // Frame 1: strong collision establishes deflected state on both stateless and smoothed solvers.
        stateless.update(hit_poses, w_stateless);
        smoothed.update(hit_poses, w_hit);
        check(!w_stateless.empty() && w_hit.size() == w_stateless.size());

        // Frame 2: collider moves away -> stateless clears immediately, smoothed decays smoothly.
        w_stateless.clear();
        stateless.update(rest_poses, w_stateless);
        smoothed.update(rest_poses, w_recover);
        check(w_stateless.empty());
        check(!w_recover.empty());
        const auto angle_mag = [](const std::array<float, 4>& q) {
            return std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2]);
        };
        check(angle_mag(w_recover.front().local_rotation) > .001f);
        check(angle_mag(w_recover.front().local_rotation) < angle_mag(w_hit.front().local_rotation));

        // After reset(), temporal history is purged -> rest_poses immediately emits zero writes.
        smoothed.reset();
        smoothed.update(rest_poses, w_reset);
        check(w_reset.empty());
    }

    // Parameter & minimum-chain validation.
    const auto expect_throw = [&](auto&& fn) {
        bool threw = false;
        try {
            fn();
        } catch (const std::exception&) {
            threw = true;
        }
        check(threw);
    };
    {
        api::SegmentContactInput two_chains = input;
        two_chains.chains.pop_back();
        two_chains.closed = true;
        expect_throw([&] { api::PrepareSegmentContact(two_chains, rig); });
        two_chains.closed = false;
        auto two_open = api::PrepareSegmentContact(two_chains, rig);
        check(two_open.targets.size() == 6);

        api::SegmentContactInput one_chain = two_chains;
        one_chain.chains.pop_back();
        expect_throw([&] { api::PrepareSegmentContact(one_chain, rig); });

        auto bad = input;
        bad.margin = -0.001f;
        expect_throw([&] { api::PrepareSegmentContact(bad, rig); });
        bad = input;
        bad.drape = -0.05f;
        expect_throw([&] { api::PrepareSegmentContact(bad, rig); });
        bad = input;
        bad.smoothing = 1.0f;
        expect_throw([&] { api::PrepareSegmentContact(bad, rig); });
    }
}
