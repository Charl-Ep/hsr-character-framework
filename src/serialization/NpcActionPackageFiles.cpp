#include <hksr/framework/assets/NpcActionPackage.hpp>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace hksr::framework {
std::shared_ptr<const NpcActionLibrary> ReadNpcActionPackages(const std::filesystem::path& directory) {
    auto out = std::make_shared<NpcActionLibrary>();
    if (!std::filesystem::exists(directory))
        return out;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(directory))
        if (entry.is_regular_file() && entry.path().filename() == "npc-actions.json")
            files.push_back(entry.path());
    std::sort(files.begin(), files.end());
    std::set<std::string> duplicated;
    for (const auto& file : files) {
        try {
            std::ifstream input(file, std::ios::binary);
            if (!input)
                throw std::runtime_error("cannot open NPC action package");
            const std::string text(std::istreambuf_iterator<char>(input), {});
            if (input.bad())
                throw std::runtime_error("cannot read NPC action package");
            auto value = std::make_shared<const NpcActionPackage>(ParseNpcActionPackage(text));
            if (duplicated.count(value->id) || !out->packages.emplace(value->id, value).second) {
                duplicated.insert(value->id);
                out->packages.erase(value->id);
                out->package_errors[value->id] = "duplicate NPC action package ID";
            }
        } catch (const std::exception& error) {
            out->file_errors.push_back(file.u8string() + ": " + error.what());
        }
    }
    return out;
}
std::shared_ptr<const NpcActionLibrary> ReadNpcActionPackages(const std::filesystem::path& builtin_directory,
                                                              const std::filesystem::path& user_directory) {
    auto builtin = ReadNpcActionPackages(builtin_directory);
    auto user = ReadNpcActionPackages(user_directory);
    auto merged = std::make_shared<NpcActionLibrary>(*builtin);
    merged->file_errors.insert(merged->file_errors.end(), user->file_errors.begin(), user->file_errors.end());
    for (const auto& [id, error] : user->package_errors) {
        if (merged->packages.count(id)) {
            merged->file_errors.push_back("user NPC action package " + id + ": " + error +
                                          " (keeping built-in package)");
        } else {
            merged->package_errors[id] = error;
        }
    }
    for (const auto& [id, package] : user->packages) {
        if (merged->packages.count(id))
            merged->notices.push_back("user NPC action package overrides built-in: " + id);
        merged->package_errors.erase(id);
        merged->packages[id] = package;
    }
    return merged;
}
}
