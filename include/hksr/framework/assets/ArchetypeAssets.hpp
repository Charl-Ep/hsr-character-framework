#pragma once
#include <hksr/animation/ActorExpressionProfile.hpp>
#include <hksr/entity/EntityCreationTypes.hpp>
#include <hksr/model/ArtAssembly.hpp>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {

struct ArchetypeDefaults {
    std::string face_animator_path;
    std::string face_renderer_name = "Face";
    std::string mask_renderer_name = "Face_Mask";
    std::optional<api::ArtLookAtSpec> look_at;
    std::optional<api::ArtCapsuleOcclusionSpec> capsule_occlusion;
    std::optional<api::ArtEmoEyeSpec> emo_eye;
    api::ExpressionMaskPaths expression_masks;
    api::ExpressionDefaultClipNames expression_defaults;
    std::vector<std::string> brow_clips, eye_clips, mouth_clips;
};

// Pure serialization parsers (no file IO, no game calls).
std::vector<api::ArtSkeletonNode> ParseSkeletonNodes(std::string_view json);
ArchetypeDefaults ParseArchetypeDefaults(std::string_view json);
void MergeArtComponentsOverlay(ArchetypeDefaults& base, std::string_view overlay_json);

// Process-scoped built-in Assets/ root (e.g. "<mod>/Assets"), containing:
//   archetypes/<family>-avatar.bundle
//   archetypes/<family>-expressions.bundle
//   archetypes/<family>-defaults.json
void SetArchetypeAssetsRoot(std::filesystem::path assets_root);
std::filesystem::path GetArchetypeAssetsRoot();

// Helper path resolvers under an Assets/ root.
std::filesystem::path ArchetypeAvatarBundlePath(const std::filesystem::path& assets_root,
                                                api::ExplorationArchetype archetype);
std::filesystem::path ArchetypeExpressionsBundlePath(const std::filesystem::path& assets_root,
                                                     api::ExplorationArchetype archetype);
std::filesystem::path ArchetypeDefaultsJsonPath(const std::filesystem::path& assets_root,
                                                api::ExplorationArchetype archetype);
ArchetypeDefaults LoadArchetypeDefaults(const std::filesystem::path& assets_root,
                                        api::ExplorationArchetype archetype);

} // namespace hksr::framework
