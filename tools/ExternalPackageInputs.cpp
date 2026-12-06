#include "ExternalPackageInputs.hpp"
#include <fstream>
#include <iterator>
#include <hksr/framework/assets/CharacterPackageInputs.hpp>

namespace hksr::research {
LoadedExternalPackage ReadExternalPackage(const std::filesystem::path &descriptor,
                                          const framework::AssetReadLog &log) {
    std::string stage = "descriptor_path";
    try {
        if (descriptor.empty() || !descriptor.is_absolute() ||
            descriptor.native().find(L'\0') != std::wstring::npos)
            throw std::invalid_argument("external descriptor requires an absolute path without NUL");
        LoadedExternalPackage out;
        stage = "package_load";
        auto loaded = framework::ReadLocatedPackage(descriptor, {}, log);
        out.descriptor = std::filesystem::u8path(loaded.locator.descriptor_file);
        out.package = std::move(loaded.package);
        stage = "descriptor_parse";
        if (out.package.source != framework::SourceKind::External || !out.package.appearance)
            throw std::invalid_argument("source_external requires an external package with appearance");
        out.package_locator = std::move(loaded.locator);
        out.payload = std::move(loaded.inputs.model);
        out.expression_profile = std::move(loaded.inputs.expression);
        out.expression_error = std::move(loaded.inputs.expression_error);
        out.local_actions = std::move(loaded.inputs.local_actions);
        out.local_actions_error = std::move(loaded.inputs.local_actions_error);
        return out;
    } catch (const framework::LocatedPackageReadError &error) {
        throw ExternalPackageReadError(error.stage == "package_inputs" ? "payload_load" : error.stage, error.what());
    } catch (const std::exception &error) {
        throw ExternalPackageReadError(std::move(stage), error.what());
    }
}
} // namespace hksr::research
