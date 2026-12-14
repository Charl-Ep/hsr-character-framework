#include <hksr/framework/assets/LocatedPackageInputs.hpp>
#include <hksr/framework/assets/PackageArchive.hpp>
#include <stdexcept>

namespace hksr::framework {
LocatedPackageInputs ReadLocatedPackage(const std::filesystem::path &descriptor,
                                       std::optional<std::string> expected_id, const AssetReadLog &log) {
    std::string stage = "descriptor_path";
    try {
        if (descriptor.empty() || descriptor.native().find(std::filesystem::path::value_type{}) !=
                                      std::filesystem::path::string_type::npos)
            throw std::invalid_argument("package descriptor path is empty or contains NUL");
        if (expected_id && (expected_id->empty() || expected_id->find('\0') != std::string::npos))
            throw std::invalid_argument("expected package ID is empty or contains NUL");

        const auto archive = PackageArchive::Open(descriptor);

        stage = "descriptor_read";
        const std::string text = archive.ReadText(archive.DescriptorRelativePath());

        stage = "descriptor_parse";
        auto package = ParseCharacterPackage(text);
        stage = "package_identity";
        if (package.id.empty() || package.id.find('\0') != std::string::npos)
            throw std::invalid_argument("package ID is empty or contains NUL");
        if (expected_id && package.id != *expected_id)
            throw std::invalid_argument("package ID mismatch: expected " + *expected_id + ", found " + package.id);

        LocatedPackageInputs out;
        out.locator = {archive.CanonicalLocator().u8string(), package.id};
        out.package = std::move(package);
        stage = "package_inputs";
        out.inputs = LoadCharacterPackageInputs(archive, out.package, log);
        return out;
    } catch (const std::exception &error) {
        throw LocatedPackageReadError(std::move(stage), error.what());
    }
}
}
