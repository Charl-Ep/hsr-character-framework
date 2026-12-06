#pragma once
#include <hksr/animation/ActorExpressionProfile.hpp>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
enum class ExpressionPoseSource { Package, Official };
struct ExpressionProfileDescription {
    std::string graph_asset;
    ExpressionPoseSource pose_source = ExpressionPoseSource::Package;
    std::string pose_file, pose_asset;
    std::optional<api::ExternalExpressionGraph> external_graph;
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
ExpressionProfileInput ParseExpressionPoseFile(std::string_view);
} // namespace hksr::framework
