#include <hksr/framework/assets/CharacterPackageInputs.hpp>
#include <hksr/framework/assets/PackageArchive.hpp>
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <stdexcept>

namespace hksr::framework {
namespace {
void ResolvePhaseBundles(const PackageArchive& archive, NpcActionPhase& phase) {
    if (!phase.start_bundle.empty()) {
        std::uint64_t offset = 0;
        const auto resolved = archive.ResolveBundle(phase.start_bundle, offset);
        phase.start_path = "bundle://" + resolved + "|" + std::to_string(offset) + "|" + phase.start_address;
    }
    if (!phase.loop_bundle.empty()) {
        std::uint64_t offset = 0;
        const auto resolved = archive.ResolveBundle(phase.loop_bundle, offset);
        phase.loop_path = "bundle://" + resolved + "|" + std::to_string(offset) + "|" + phase.loop_address;
    }
}
} // namespace

CharacterPackageInputs LoadCharacterPackageInputs(const PackageArchive &archive,
                                                  const CharacterPackage &package, const AssetReadLog &log,
                                                  const std::filesystem::path &assets_root) {
    CharacterPackageInputs out;
    if (package.source == SourceKind::External)
        out.model = std::make_shared<const ModelAssetInput>(LoadModelPayload(archive, package, log, assets_root));
    if (package.expression_profile) {
        try {
            out.expression =
                LoadExpressionProfileInput(*package.expression_profile, archive, package.archetype, assets_root);
        } catch (const std::exception &error) {
            out.expression_error = error.what();
        }
    }
    if (!package.actions_file.empty()) {
        try {
            const std::string text = archive.ReadText(package.actions_file);
            auto parsed = ParseNpcActionPackage(text);
            for (auto& [key, def] : parsed.actions) {
                (void)key;
                ResolvePhaseBundles(archive, def);
                if (def.ending)
                    ResolvePhaseBundles(archive, *def.ending);
            }
            out.local_actions = std::make_shared<const NpcActionPackage>(std::move(parsed));
        } catch (const std::exception &error) {
            out.local_actions_error = error.what();
        }
    }
    return out;
}

CharacterPackageInputs LoadCharacterPackageInputs(const std::filesystem::path &directory,
                                                  const CharacterPackage &package, const AssetReadLog &log) {
    const auto archive = PackageArchive::OpenDirectory(directory);
    return LoadCharacterPackageInputs(archive, package, log);
}
} // namespace hksr::framework
