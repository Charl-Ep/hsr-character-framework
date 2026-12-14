#pragma once
#include <hksr/framework/assets/PackageSettings.hpp>
#include <hksr/framework/presentation/scene/VisualProgramState.hpp>
#include <hksr/framework/tasks/TaskControlTypes.hpp>
#include <map>
#include <optional>
#include <string>

namespace hksr::framework {
struct ExpressionSelection {
    std::optional<std::string> pose; // null means the official initial/default
    float transition_seconds = .15f;
};
// Values used to reconstruct an instance, not native requests or playback clocks.
struct CharacterRestoreState {
    std::string presentation_phase;
    std::optional<VisualProgramSnapshot> visual_state;
    std::optional<TaskSelection> task_selection;
    std::optional<TaskVisualReaction> manual_reaction;
    unsigned playback_rate = 1;
    // Logical requested selection, retained across model epochs and disk layouts.
    std::optional<ExpressionSelection> expression_selection;
    std::map<std::string, PackageSettingValue> package_settings;
};
} // namespace hksr::framework
