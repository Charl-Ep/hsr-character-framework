#pragma once
#include <hksr/framework/assets/ExternalPackageHistory.hpp>
#include <hksr/framework/character/FollowFormation.hpp>
#include <hksr/framework/character/FollowTypes.hpp>
#include <filesystem>
#include <vector>

namespace hksr::framework::ui {
// Worker-only preference IO. Interface language follows the game, not this file.
bool ReadCameraPresentations(const std::filesystem::path& file);
bool WriteCameraPresentations(const std::filesystem::path& file, bool enabled);
FollowPolicy ReadFollowPolicy(const std::filesystem::path& file);
bool WriteFollowPolicy(const std::filesystem::path& file, const FollowPolicy& policy);
FollowFormationLibrary ReadFollowFormations(const std::filesystem::path& file);
bool WriteFollowFormations(const std::filesystem::path& file, const FollowFormationLibrary& library);
std::vector<ExternalPackageRecord> ReadExternalPackageHistory(const std::filesystem::path& file);
bool WriteExternalPackageHistory(const std::filesystem::path& file,
                                 const std::vector<ExternalPackageRecord>& records);
}
