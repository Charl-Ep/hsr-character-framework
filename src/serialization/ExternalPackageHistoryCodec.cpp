#include <hksr/framework/assets/ExternalPackageHistory.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;

std::string NormalizePathKey(std::string_view path) {
    std::string out;
    out.reserve(path.size());
    for (unsigned char c : path) {
        if (c == '/')
            out.push_back('\\');
        else if (c < 128)
            out.push_back(static_cast<char>(std::tolower(c)));
        else
            out.push_back(static_cast<char>(c));
    }
    return out;
}

bool ValidText(std::string_view value) {
    return value.find('\0') == std::string_view::npos;
}
} // namespace

bool UpsertExternalPackageRecord(std::vector<ExternalPackageRecord>& records, ExternalPackageRecord record,
                                 std::size_t max_entries) {
    if (record.descriptor_file.empty() || !ValidText(record.descriptor_file) || !ValidText(record.id) ||
        !ValidText(record.display_name) || max_entries == 0)
        return false;
    const auto key = NormalizePathKey(record.descriptor_file);
    const auto prior = std::find_if(records.begin(), records.end(), [&](const ExternalPackageRecord& item) {
        return NormalizePathKey(item.descriptor_file) == key;
    });
    if (prior != records.end() && prior == records.begin() && *prior == record)
        return false;
    if (prior != records.end())
        records.erase(prior);
    records.insert(records.begin(), std::move(record));
    if (records.size() > max_entries)
        records.resize(max_entries);
    return true;
}

bool RemoveExternalPackageRecord(std::vector<ExternalPackageRecord>& records, std::string_view descriptor_file) {
    if (descriptor_file.empty())
        return false;
    const auto key = NormalizePathKey(descriptor_file);
    const auto old_size = records.size();
    records.erase(std::remove_if(records.begin(), records.end(), [&](const ExternalPackageRecord& item) {
                      return NormalizePathKey(item.descriptor_file) == key;
                  }),
                  records.end());
    return records.size() != old_size;
}

std::string EncodeExternalPackageHistory(const std::vector<ExternalPackageRecord>& records) {
    Json list = Json::array();
    for (const auto& item : records) {
        if (item.descriptor_file.empty() || !ValidText(item.descriptor_file))
            continue;
        list.push_back({{"id", item.id},
                        {"display_name", item.display_name},
                        {"descriptor_file", item.descriptor_file}});
    }
    const Json root = {
        {"format", "hksr.external-package-history"},
        {"version", 1},
        {"packages", std::move(list)},
    };
    return root.dump(2) + "\n";
}

std::vector<ExternalPackageRecord> DecodeExternalPackageHistory(std::string_view text) {
    std::vector<ExternalPackageRecord> out;
    if (text.empty())
        return out;
    const auto root = Json::parse(text.begin(), text.end());
    if (!root.is_object() || root.value("format", std::string{}) != "hksr.external-package-history" ||
        !root.contains("packages") || !root.at("packages").is_array())
        return out;
    std::vector<std::string> seen;
    for (const auto& row : root.at("packages")) {
        if (!row.is_object() || !row.contains("descriptor_file") || !row.at("descriptor_file").is_string())
            continue;
        ExternalPackageRecord item;
        item.descriptor_file = row.at("descriptor_file").get<std::string>();
        if (row.contains("id") && row.at("id").is_string())
            item.id = row.at("id").get<std::string>();
        if (row.contains("display_name") && row.at("display_name").is_string())
            item.display_name = row.at("display_name").get<std::string>();
        if (item.descriptor_file.empty() || !ValidText(item.descriptor_file) || !ValidText(item.id) ||
            !ValidText(item.display_name))
            continue;
        const auto key = NormalizePathKey(item.descriptor_file);
        if (std::find(seen.begin(), seen.end(), key) != seen.end())
            continue;
        seen.push_back(key);
        out.push_back(std::move(item));
        if (out.size() >= 32)
            break;
    }
    return out;
}
} // namespace hksr::framework
