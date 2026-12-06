#pragma once
#include <hksr/framework/assets/LocatedPackageInputs.hpp>
#include <memory>
#include <stdexcept>

namespace hksr::research {
struct LoadedExternalPackage {
    std::filesystem::path descriptor;
    framework::CharacterPackage package;
    std::shared_ptr<const framework::ModelAssetInput> payload;
    std::shared_ptr<const framework::ExpressionProfileInput> expression_profile;
    std::string expression_error;
    std::shared_ptr<const framework::NpcActionPackage> local_actions;
    std::string local_actions_error;
    framework::PackageLocator package_locator;
};
class ExternalPackageReadError : public std::runtime_error {
  public:
    ExternalPackageReadError(std::string stage, const std::string &error)
        : std::runtime_error(error), stage(std::move(stage)) {}
    const std::string stage;
};
// Worker-only file IO. The returned values contain no engine objects.
LoadedExternalPackage ReadExternalPackage(const std::filesystem::path &descriptor,
                                          const framework::AssetReadLog &log = {});
} // namespace hksr::research
