#include <hksr/framework/assets/CharacterPackageInputs.hpp>
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace hksr::framework {
CharacterPackageInputs LoadCharacterPackageInputs(const std::filesystem::path &directory,
                                                  const CharacterPackage &package, const AssetReadLog &log) {
    CharacterPackageInputs out;
    if (package.source == SourceKind::External)
        out.model = std::make_shared<const ModelAssetInput>(LoadModelPayload(directory, package, log));
    if (package.expression_profile) {
        try {
            out.expression = LoadExpressionProfileInput(*package.expression_profile, directory);
        } catch (const std::exception &error) {
            out.expression_error = error.what();
        }
    }
    if (!package.actions_file.empty()) {
        try {
            const auto path = directory / std::filesystem::u8path(package.actions_file);
            std::ifstream stream(path, std::ios::binary);
            if (!stream)
                throw std::runtime_error("unable to open package actions file: " + package.actions_file);
            const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
            out.local_actions = std::make_shared<const NpcActionPackage>(ParseNpcActionPackage(text));
        } catch (const std::exception &error) {
            out.local_actions_error = error.what();
        }
    }
    return out;
}
} // namespace hksr::framework
