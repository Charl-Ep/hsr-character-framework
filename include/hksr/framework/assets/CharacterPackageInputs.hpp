#pragma once
#include "ModelPayload.hpp"
#include "NpcActionPackage.hpp"

namespace hksr::framework {
class PackageArchive;
struct ExpressionProfileInput;
struct CharacterPackageInputs {
    std::shared_ptr<const ModelAssetInput> model;
    std::shared_ptr<const ExpressionProfileInput> expression;
    std::string expression_error;
    std::shared_ptr<const NpcActionPackage> local_actions;
    std::string local_actions_error;
};
// Worker-only file IO. Optional expression or bundled-action failures do not
// discard valid model inputs; schema/mesh failures retain source error semantics.
CharacterPackageInputs LoadCharacterPackageInputs(const std::filesystem::path &package_directory,
                                                  const CharacterPackage &, const AssetReadLog &log = {});
CharacterPackageInputs LoadCharacterPackageInputs(const PackageArchive &archive,
                                                  const CharacterPackage &, const AssetReadLog &log = {},
                                                  const std::filesystem::path &assets_root = {});
} // namespace hksr::framework
