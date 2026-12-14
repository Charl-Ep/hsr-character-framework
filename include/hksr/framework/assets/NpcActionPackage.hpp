#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
enum class NpcCueKind { Sound, Effect };
struct NpcActionCue {
    std::string asset, stop_on_clip_exit;
    double normalized_time = 0;
    NpcCueKind kind = NpcCueKind::Sound;
    bool successor = false;
    int exit_fade_ms = 0;
};
struct NpcActionTransition {
    // Relative to the length of the start clip.
    double exit_time = 1;
    double blend_duration = 0;
};
using NpcActionTransitions = std::map<std::string, std::map<std::string, NpcActionTransition>>;
struct NpcActionPhase {
    std::string indexed_name, start_path, loop_path;
    std::vector<NpcActionCue> cues;
    bool look_at = false;
    std::string start_bundle, start_address;
    std::string loop_bundle, loop_address;
};
struct NpcActionDefinition : NpcActionPhase {
    std::string display_name, character_package;
    std::map<std::string, std::string, std::less<>> source_names;
    std::optional<NpcActionPhase> ending;
};
struct NpcActionPackage {
    std::string id, display_name;
    std::map<std::string, NpcActionDefinition> actions;
    NpcActionTransition default_transition;
};
struct NpcActionLibrary {
    std::uint64_t revision = 0;
    std::map<std::string, std::shared_ptr<const NpcActionPackage>> packages;
    std::map<std::string, std::string> package_errors;
    std::vector<std::string> file_errors;
    std::vector<std::string> notices;
};
NpcActionPackage ParseNpcActionPackage(std::string_view);
// Worker IO only. Invalid files/duplicate IDs do not discard unrelated packages.
std::shared_ptr<const NpcActionLibrary> ReadNpcActionPackages(const std::filesystem::path& directory);
// Reads framework built-in packages first, then user extension packages.
// A valid user package with the same ID overrides the built-in entry and records a notice.
std::shared_ptr<const NpcActionLibrary> ReadNpcActionPackages(const std::filesystem::path& builtin_directory,
                                                              const std::filesystem::path& user_directory);
}
