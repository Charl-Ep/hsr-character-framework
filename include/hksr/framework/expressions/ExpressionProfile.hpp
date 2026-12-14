#pragma once
#include <hksr/animation/ActorExpressionProfile.hpp>
#include <hksr/entity/EntityCreationTypes.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
class PackageArchive;
enum class ExpressionPoseSource { Package, Official };
struct ExpressionProfileDescription {
    std::string graph_asset;
    ExpressionPoseSource pose_source = ExpressionPoseSource::Package;
    std::string pose_file, pose_asset;
    std::optional<api::ExternalExpressionGraph> external_graph;
    // Schema 3 pure-clip-bundle expression graph (zero character GraphEmotion.asset).
    bool clip_bundle_graph = false;
    bool use_archetype_clips = true;
    std::string clips_bundle;
    std::string animator_path, face_path, mask_path;
    std::optional<api::ExpressionDefaultClipNames> default_clips;
    std::vector<std::string> brow_clips, eye_clips, mouth_clips;
    std::optional<api::ExpressionMaskPaths> mask_paths;
};
struct ExpressionPoseChoice {
    std::string id, display_name;
};
struct ExpressionProfileInput {
    api::ActorExpressionProfileInput native;
    std::vector<ExpressionPoseChoice> choices;
};
// Bare presentation.expression_profile JSON object. No game calls or file IO.
ExpressionProfileDescription ParseExpressionProfileDescription(std::string_view);
// Worker-side resource IO. Package paths cannot escape the package directory.
std::shared_ptr<const ExpressionProfileInput>
LoadExpressionProfileInput(const ExpressionProfileDescription &,
                           const std::filesystem::path &package_directory);
std::shared_ptr<const ExpressionProfileInput>
LoadExpressionProfileInput(const ExpressionProfileDescription &,
                           const PackageArchive &archive,
                           api::ExplorationArchetype archetype,
                           const std::filesystem::path &assets_root = {});
ExpressionProfileInput ParseExpressionPoseFile(std::string_view);
} // namespace hksr::framework
