#pragma once
#include <hksr/framework/assets/CharacterPackage.hpp>
#include <hksr/framework/assets/MeshAssets.hpp>
#include <hksr/framework/assets/MaterialAssets.hpp>
#include <hksr/framework/assets/SecondaryMotionAssets.hpp>
#include <hksr/framework/assets/PoseDrivers.hpp>
#include <hksr/model/ArtAssembly.hpp>
#include <cstdint>
#include <functional>
#include <optional>

namespace hksr::framework {
class PackageArchive;
struct ResolvedMeshBundle {
    std::string file;
    std::uint64_t offset = 0;
    std::string asset;
};
// File I/O belongs before engine-thread assembly. Plain owned data, no SDK
// references or process addresses. Call once per loaded package, not per frame.
struct ModelAssetInput {
    AssetManifest manifest;
    std::vector<MeshData> meshes;
    std::vector<std::optional<ResolvedMeshBundle>> mesh_bundles;
    MaterialAssets materials;
    std::vector<std::vector<std::uint8_t>> texture_payloads;
    ShapeData shapes = ShapeData::None;
    std::optional<api::ArtSecondaryMotionInput> secondary_motion;
    std::optional<PoseDriverInput> pose_drivers;
    std::string local_art_bundle;
    std::optional<api::ExplorationControllerConfig> exploration_controller;
    SegmentContactAsset segment_contact;
    // Populated for Schema 3 pure-code independent Art assembly (zero template_prefab).
    std::optional<api::ArtAssemblyInput> independent_art;
};
using AssetReadLog = std::function<void(const std::string&)>;
ModelAssetInput LoadModelPayload(const std::filesystem::path& package_directory, const CharacterPackage& package,
                                 const AssetReadLog& log = {});
ModelAssetInput LoadModelPayload(const PackageArchive& archive, const CharacterPackage& package,
                                 const AssetReadLog& log = {},
                                 const std::filesystem::path& assets_root = {});
}
