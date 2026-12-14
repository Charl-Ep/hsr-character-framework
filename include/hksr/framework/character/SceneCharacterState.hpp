#pragma once
#include <hksr/framework/character/SceneAddress.hpp>
#include <hksr/framework/character/SessionStatus.hpp>
#include <hksr/framework/character/ControlValues.hpp>
#include <hksr/framework/assets/CharacterPackage.hpp>
#include <hksr/framework/assets/NpcActionPackage.hpp>
#include <hksr/framework/presentation/model/HandoffStatus.hpp>
#include <hksr/framework/presentation/scene/VisualProgramState.hpp>
#include <hksr/framework/tasks/TaskControlTypes.hpp>
#include <hksr/model/CharacterOutfit.hpp>
#include <hksr/framework/expressions/ExpressionProfileRuntime.hpp>
#include <hksr/framework/character/LocalInteraction.hpp>
#include <hksr/framework/appearance/AppearanceTypes.hpp>

namespace hksr::framework {
struct SceneCreation {
    std::uint64_t id;
    CharacterPlacement placement;
};
struct ActionIntentStatus {
    std::uint64_t id = 0, creation = 0;
    ActionIntentPhase phase = ActionIntentPhase::Waiting;
    std::optional<ActionOutcome> outcome;
    std::string detail;
};
enum class LookSupportKind { None, Existing, Prepared, NotAuthored, Pending };
struct LookSupportStatus {
    LookSupportKind kind = LookSupportKind::None;
    std::string source;
    std::vector<std::string> errors;
    bool Empty() const {
        return kind == LookSupportKind::None && source.empty() && errors.empty();
    }
    bool operator==(const LookSupportStatus& other) const {
        return kind == other.kind && source == other.source && errors == other.errors;
    }
    bool operator!=(const LookSupportStatus& other) const {
        return !(*this == other);
    }
};
inline std::string FormatLookSupportCode(const LookSupportStatus& status) {
    if (status.Empty())
        return {};
    std::string out = status.kind == LookSupportKind::Existing      ? "existing"
                      : status.kind == LookSupportKind::Prepared    ? "prepared"
                      : status.kind == LookSupportKind::NotAuthored ? "not_authored"
                      : status.kind == LookSupportKind::Pending     ? "pending"
                                                                    : "";
    for (const auto& error : status.errors)
        out += (out.empty() ? "" : "; ") + error;
    if (!status.source.empty())
        out += (out.empty() ? "source=" : "; source=") + status.source;
    return out;
}
struct ActorCapabilities {
    bool has_exploration = true;
    bool has_battle = false;
    ActionDomain default_domain = ActionDomain::Exploration;
    bool supports_follow = true;
    bool supports_gaze = true;
    bool framework_auto_gaze = false;
    bool uses_independent_clips = false;
};
struct SceneCharacterStatus {
    std::uint64_t id = 0, creations = 0;
    std::uint64_t revision = 0, active_revision = 0;
    // Observed loaded owner plus adopted private appearance, not GPU/visual
    // acceptance or completion of optional events, effects and actions.
    bool creation_ready = false;
    std::string creation_error;
    bool enabled = true, active = false, deleting = false;
    std::size_t retiring = 0, pending_inputs = 0;
    std::string scene, error;
    ActorCapabilities capabilities;
    std::string battle_idle_state;
    std::string presentation_phase;
    bool visual_phase_override = false;
    VisualBranchState branch_state;
    std::string visual_program;
    std::map<std::string, std::string> program_actions; // action key -> body state
    std::optional<CharacterSessionStatus> session;
    CharacterPackage package;
    CharacterPlacement placement;
    LookIntent look;
    FollowStatus follow;
    std::optional<HandoffStatus> handoff;
    std::optional<ActionPlaybackStatus> playback;
    std::optional<ControlStatus> controls;
    LookSupportStatus look_support;
    std::optional<api::CharacterOutfitStatus> outfit;
    std::optional<ActionIntentStatus> action;
    bool transient = false;
    std::string task_catalog;
    std::uint64_t task_catalog_revision = 0;
    std::shared_ptr<const CharacterTaskStatus> tasks;
    std::uint32_t skin_id = 0;
    unsigned playback_rate = 1;
    std::string playback_error;
    std::shared_ptr<const NpcActionLibrary> npc_action_library;
    std::string local_actions_id;
    std::vector<std::string> action_package_errors;
    std::optional<ExpressionProfileStatus> expression;
    std::optional<LocalInteractionView> interaction;
    std::vector<PackageSettingState> package_settings;
    std::optional<SegmentContactStatus> segment_contact;
};
}
