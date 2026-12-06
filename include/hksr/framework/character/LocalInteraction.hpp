#pragma once
#include <hksr/framework/presentation/playback/ActionTypes.hpp>
#include <hksr/math/SpatialTypes.hpp>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
struct LocalInteractionCue {
    std::optional<NpcPackageSelection> action;
    std::string sound, expression, event;
    bool Configured() const { return action || !sound.empty() || !expression.empty() || !event.empty(); }
};
struct LocalDialogueChoice {
    std::string label, next, requires_flag, set_flag;
    LocalInteractionCue cue;
};
struct LocalDialogueNode {
    std::string text;
    LocalInteractionCue cue;
    std::vector<LocalDialogueChoice> choices;
};
struct LocalInteraction {
    float enter_distance = 2.5f, exit_distance = 3.0f;
    bool distance_set = false;
    float label_height = 1.4f;
    bool look_at_player = false;
    bool look_at_player_set = false;
    std::string nameplate, nameplate_icon, prompt, start;
    LocalInteractionCue enter, exit;
    std::map<std::string, LocalDialogueNode> dialogue;
    std::map<std::string, LocalInteractionCue> events;
    bool HasProximity() const {
        return look_at_player || !nameplate.empty() || !prompt.empty() || !dialogue.empty() ||
               enter.Configured() || exit.Configured();
    }
};
struct LocalInteractionView {
    bool nearby = false, conversation = false;
    std::uint64_t revision = 0;
    std::string nameplate, prompt, text, last_event, error;
    std::vector<std::string> choices;
    std::optional<api::Position3> viewport;
};
LocalInteraction ParseLocalInteraction(std::string_view);
}
