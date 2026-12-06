#pragma once
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
struct ExternalPackageRecord {
    std::string id;
    std::string display_name;
    std::string descriptor_file;
    bool operator==(const ExternalPackageRecord& other) const {
        return id == other.id && display_name == other.display_name &&
               descriptor_file == other.descriptor_file;
    }
    bool operator!=(const ExternalPackageRecord& other) const {
        return !(*this == other);
    }
};

std::string EncodeExternalPackageHistory(const std::vector<ExternalPackageRecord>& records);
std::vector<ExternalPackageRecord> DecodeExternalPackageHistory(std::string_view text);
bool UpsertExternalPackageRecord(std::vector<ExternalPackageRecord>& records, ExternalPackageRecord record,
                                 std::size_t max_entries = 32);
bool RemoveExternalPackageRecord(std::vector<ExternalPackageRecord>& records, std::string_view descriptor_file);
} // namespace hksr::framework
