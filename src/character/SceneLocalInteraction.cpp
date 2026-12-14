#include <hksr/framework/character/SceneCharacters.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hksr::framework {
namespace {
float DistanceSquared(api::Position3 a, api::Position3 b) {
    const auto x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x * x + y * y + z * z;
}
bool Exploration(const api::WorldFrame& frame) {
    return frame.battle.read.returned && !frame.battle.value && frame.disposing.read.returned &&
           !frame.disposing.value && !(frame.paused.read.returned && frame.paused.value);
}
}
void SceneCharacters::QueueInteractionAction(Entry& entry, const NpcPackageSelection& action) {
    CheckNpcPackageSelection(action, entry.plan.npc_action_library ? *entry.plan.npc_action_library : *npc_action_library_);
    auto& epoch = *entry.active;
    NpcMotion request;
    request.package = action;
    epoch.session->Queue(ActionDomain::Exploration, BindNpcMotion(std::move(request), entry.plan));
    epoch.interaction->action = true;
}
bool SceneCharacters::ServiceInteractionSounds(InteractionState* state, bool alive) {
    if (!state)
        return true;
    auto& sounds = state->sounds;
    for (auto it = sounds.begin(); it != sounds.end();) {
        (*it)->Service(alive);
        if (!(*it)->Status().error.empty())
            state->view.error = (*it)->Status().error;
        if ((*it)->Status().closed)
            it = sounds.erase(it);
        else
            ++it;
    }
    return sounds.empty();
}
void SceneCharacters::ApplyInteractionCue(Entry& entry, const LocalInteractionCue& cue) {
    auto& epoch = *entry.active;
    auto& state = *epoch.interaction;
    const auto apply = [&](const LocalInteractionCue& value) {
        if (value.action && entry.intent_owner == Entry::IntentOwner::Action && !entry.action) {
            try {
                QueueInteractionAction(entry, *value.action);
            } catch (const std::exception& e) {
                state.view.error = e.what();
            }
        }
        if (!value.expression.empty()) {
            std::string error;
            if (epoch.session->RequestExpression({value.expression, 0}, error))
                state.expression = true;
            else
                state.view.error = std::move(error);
        }
        if (!value.sound.empty()) {
            try {
                auto sound = services_.handoff.sound
                                 ? services_.handoff.sound(VisualTarget(entry.status.id).token, epoch.world, value.sound)
                                 : nullptr;
                if (sound)
                    state.sounds.push_back(std::move(sound));
                else
                    state.view.error = "actor audio is unavailable";
            } catch (const std::exception& e) {
                state.view.error = e.what();
            }
        }
    };
    apply(cue);
    if (!cue.event.empty()) {
        state.view.last_event = cue.event;
        apply(entry.plan.package.local_interaction->events.at(cue.event));
    }
}
void SceneCharacters::RestoreInteraction(Entry& entry) {
    auto& epoch = *entry.active;
    auto& state = *epoch.interaction;
    if (state.expression) {
        std::string error;
        if (!epoch.session->RequestExpression(entry.restore.expression_selection.value_or(ExpressionSelection{}), error))
            state.view.error = std::move(error);
        state.expression = false;
    }
    if (state.action && entry.action) {
        epoch.action_intent = 0;
        state.action = false;
    }
}
void SceneCharacters::SetInteractionNode(Entry& entry, std::string node) {
    auto& state = *entry.active->interaction;
    state.node = std::move(node);
    ++state.view.revision;
    state.view.conversation = !state.node.empty();
    state.view.text.clear();
    state.view.choices.clear();
    state.choices.clear();
    const auto& profile = *entry.plan.package.local_interaction;
    if (!state.view.conversation)
        return;
    const auto& current = profile.dialogue.at(state.node);
    state.view.text = current.text;
    for (std::size_t i = 0; i < current.choices.size(); ++i) {
        const auto& choice = current.choices[i];
        if (choice.requires_flag.empty() || state.flags.count(choice.requires_flag)) {
            state.choices.push_back(i);
            state.view.choices.push_back(choice.label);
        }
    }
    ApplyInteractionCue(entry, current.cue);
}
void SceneCharacters::ChooseInteraction(std::uint64_t id, std::uint64_t creation, std::uint64_t revision,
                                        std::optional<std::size_t> choice, bool close, const api::WorldFrame& frame) {
    auto& entry = Edit(id);
    if (!Exploration(frame) || !Active(id, frame) || entry.active->creation != creation || !entry.active->interaction)
        throw std::runtime_error("local interaction requires a live nearby character");
    auto& state = *entry.active->interaction;
    if (!state.view.nearby || state.view.revision != revision)
        throw std::runtime_error("local interaction changed");
    const auto& profile = *entry.plan.package.local_interaction;
    if (close) {
        SetInteractionNode(entry, {});
        RestoreInteraction(entry);
    } else if (!choice) {
        if (state.view.conversation || profile.start.empty())
            throw std::runtime_error("local conversation cannot be opened");
        SetInteractionNode(entry, profile.start);
    } else {
        if (!state.view.conversation || *choice >= state.choices.size())
            throw std::runtime_error("local dialogue choice unavailable");
        const auto& option = profile.dialogue.at(state.node).choices[state.choices[*choice]];
        if (!option.set_flag.empty())
            state.flags.insert(option.set_flag);
        ApplyInteractionCue(entry, option.cue);
        SetInteractionNode(entry, option.next);
        if (option.next.empty() && option.cue.expression.empty())
            RestoreInteraction(entry);
    }
}
void SceneCharacters::ServiceInteraction(Entry& entry, const api::WorldFrame& frame, bool ready,
                                          std::optional<api::PlacementSnapshot>& player) {
    const auto profile = entry.plan.package.local_interaction;
    auto& epoch = *entry.active;
    if (!profile || !epoch.controls)
        return;
    const bool proximity = profile->HasProximity() && bool(interaction_player_);
    if (!epoch.interaction)
        epoch.interaction = std::make_unique<InteractionState>();
    auto& state = *epoch.interaction;
    const auto& pose = epoch.controls->Status().live;
    ServiceInteractionSounds(&state, true);
    const auto valid = ready && Exploration(frame) && pose.ready;
    state.view.nameplate = profile->nameplate_icon.empty() ? profile->nameplate
                           : profile->nameplate.empty() ? profile->nameplate_icon
                                                        : profile->nameplate_icon + " " + profile->nameplate;
    state.view.prompt = profile->prompt;
    state.view.viewport.reset();
    try {
        if (valid && proximity && !player)
            player = interaction_player_(frame);
        const auto range = state.view.nearby ? profile->exit_distance : profile->enter_distance;
        const auto nearby = valid && proximity && player->ready &&
                            DistanceSquared(pose.position, player->position) <= range * range;
        if (nearby != state.view.nearby) {
            state.view.nearby = nearby;
            ++state.view.revision;
            if (nearby) {
                ApplyInteractionCue(entry, profile->enter);
            } else {
                SetInteractionNode(entry, {});
                RestoreInteraction(entry);
                ServiceInteractionSounds(&state, false);
                if (valid)
                    ApplyInteractionCue(entry, profile->exit);
            }
        }
        if (valid && interaction_project_ && (!state.view.nameplate.empty() || nearby)) {
            auto point = pose.position;
            point.y += profile->label_height;
            try {
                state.view.viewport = interaction_project_(point);
            } catch (const std::exception& e) {
                state.view.error = e.what();
            }
        }
    } catch (const std::exception& e) {
        state.view.error = e.what();
    }
}
void SceneCharacters::ServiceAutoGaze(Entry& entry, const api::WorldFrame& frame, bool ready,
                                      std::optional<api::PlacementSnapshot>& player) {
    auto& epoch = *entry.active;
    if (!epoch.controls)
        return;
    // Official NPCs manage their own proximity triggers; automatic proximity candidate
    // registration here applies to external exploration carriers only.
    if (!entry.status.capabilities.framework_auto_gaze)
        return;
    const auto* handoff = epoch.session ? epoch.session->Handoff() : nullptr;
    const bool exploration_domain = handoff && handoff->Status().ready_domain == ActionDomain::Exploration;
    const auto& pose = epoch.controls->Status().live;
    const bool valid = ready && exploration_domain && Exploration(frame) && pose.ready &&
                       bool(player_) && bool(interaction_player_);
    if (!valid) {
        epoch.auto_gaze_nearby = false;
        epoch.controls->OfferAutoGaze(nullptr);
        return;
    }
    const auto profile = entry.plan.package.local_interaction;
    const bool in_conversation = epoch.interaction && epoch.interaction->view.conversation;
    if (profile && profile->look_at_player_set && !profile->look_at_player) {
        epoch.auto_gaze_nearby = false;
        epoch.controls->OfferAutoGaze(nullptr);
        return;
    }
    try {
        if (!player)
            player = interaction_player_(frame);
        if (!player || !player->ready) {
            epoch.auto_gaze_nearby = false;
            epoch.controls->OfferAutoGaze(nullptr);
            return;
        }
        // Default 3.0 m enter / 3.4 m exit hysteresis, or explicit package
        // local_interaction proximity radii when explicitly configured.
        const float enter_dist = (profile && profile->distance_set) ? profile->enter_distance : 3.0f;
        const float exit_dist = (profile && profile->distance_set) ? profile->exit_distance : 3.4f;
        const float range = epoch.auto_gaze_nearby ? exit_dist : enter_dist;
        epoch.auto_gaze_nearby = DistanceSquared(pose.position, player->position) <= range * range;

        if (handoff && !handoff->ActiveClipAllowsLookAt()) {
            epoch.controls->OfferAutoGaze(nullptr);
            return;
        }

        api::GameEntity* player_entity = player_(frame);
        if (!player_entity) {
            epoch.controls->OfferAutoGaze(nullptr);
            return;
        }
        if (in_conversation)
            epoch.controls->OfferAutoGaze(player_entity, api::AutoGazeSource::Dialog);
        else if (epoch.auto_gaze_nearby)
            epoch.controls->OfferAutoGaze(player_entity, api::AutoGazeSource::Trigger);
        else
            epoch.controls->OfferAutoGaze(nullptr);
    } catch (...) {
        epoch.auto_gaze_nearby = false;
        epoch.controls->OfferAutoGaze(nullptr);
    }
}
}
