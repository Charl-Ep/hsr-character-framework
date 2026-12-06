#pragma once
#include "CharacterPackageInputs.hpp"
#include "PackageLocator.hpp"
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <utility>

namespace hksr::framework {
class LocatedPackageReadError : public std::runtime_error {
  public:
    LocatedPackageReadError(std::string stage, const std::string &message)
        : std::runtime_error(stage + ": " + message), stage(std::move(stage)) {}
    const std::string stage;
};
struct LocatedPackageInputs {
    PackageLocator locator;
    CharacterPackage package;
    CharacterPackageInputs inputs;
};
// Worker-only filesystem IO. Initial selections may be relative; successful
// results always retain a canonical absolute locator. Identity is checked
// before payload IO, while optional expression errors remain independent.
LocatedPackageInputs ReadLocatedPackage(const std::filesystem::path &descriptor,
                                       std::optional<std::string> expected_id = {},
                                       const AssetReadLog &log = {});
}
