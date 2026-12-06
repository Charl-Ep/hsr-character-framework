#pragma once
#include <hksr/framework/assets/CharacterPackage.hpp>
#include <hksr/framework/assets/MeshAssets.hpp>
#include <hksr/framework/assets/MaterialAssets.hpp>
#include <hksr/framework/assets/SecondaryMotionAssets.hpp>
#include <functional>
#include <optional>

namespace hksr::framework {
// File I/O belongs before engine-thread assembly. Plain owned data, no SDK
// references or process addresses. Call once per loaded package, not per frame.
struct ModelAssetInput {
    AssetManifest manifest;
    std::vector<MeshData> meshes;
    MaterialAssets materials;
    std::vector<std::vector<std::uint8_t>> texture_payloads;
    ShapeData shapes = ShapeData::None;
    std::optional<api::ArtSecondaryMotionInput> secondary_motion;
    std::string local_art_bundle;
    std::optional<api::ExplorationControllerConfig> exploration_controller;
    SegmentContactAsset segment_contact;
};
using AssetReadLog = std::function<void(const std::string&)>;
ModelAssetInput LoadModelPayload(const std::filesystem::path& package_directory, const CharacterPackage& package,
                                 const AssetReadLog& log = {});
}
