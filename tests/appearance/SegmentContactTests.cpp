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
}
