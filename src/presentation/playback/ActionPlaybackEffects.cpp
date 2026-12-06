#include <hksr/framework/presentation/playback/ActionPlayback.hpp>
#include <hksr/framework/character/LocomotionActionFilter.hpp>
#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace hksr::framework {
namespace {
constexpr float kClipBlendInSeconds = 0.20f;
constexpr float kClipFadeOutSeconds = 0.25f;
} // namespace
void ActionPlayback::PlayClipAction(const NpcMotion& npc, void* animator) {
    if (!npc.package || !npc.definition || npc.definition->id != npc.package->package_id)
        throw std::runtime_error("independent character requires a public action package selection");
    const auto found = npc.definition->actions.find(npc.package->action_key);
    if (found == npc.definition->actions.end())
        throw std::runtime_error("public action package key unavailable: " + npc.package->action_key);
    auto transition = npc.definition->default_transition;
    if (const auto package = clip_transitions_.find(npc.package->package_id); package != clip_transitions_.end())
        if (const auto action = package->second.find(npc.package->action_key); action != package->second.end())
            transition = action->second;
    const auto& action = found->second;
    const bool ending = action.ending && clip_cues_ && clip_cues_->selection == *npc.package && !clip_cues_->ending;
    const auto& phase = ending ? *action.ending : static_cast<const NpcActionPhase&>(action);
    ClipCuePlayback next{npc.definition, *npc.package, &phase, std::vector<bool>(phase.cues.size()),
                         ++clip_serial_, transition, {}};
    next.ending = ending;
    if (clip_driver_.play)
        clip_driver_.play(animator, phase.start_path, phase.loop_path, true, std::nullopt, kClipBlendInSeconds);
    else
        engine_->PlayClips(animator, phase.start_path, phase.loop_path, true, std::nullopt, kClipBlendInSeconds);
    RetireClipCues(false);
    clip_cues_ = std::move(next);
}

api::ClipPlaybackSample ActionPlayback::ApplyClipTransition(api::ClipPlaybackSample sample) {
    if (!clip_cues_ || !sample.has_successor || !sample.start_active)
        return sample;
    auto& playback = *clip_cues_;
    const auto transition = playback.transition;
    if (sample.start_time < transition.exit_time)
        return sample;
    if (!playback.blend_began)
        playback.blend_began = sample.start_time;
    const auto duration = transition.blend_duration;
    const float weight = duration > 0 ? static_cast<float>(std::clamp(
        (sample.start_time - *playback.blend_began) / duration, 0.0, 1.0)) : 1.f;
    return clip_driver_.blend ? clip_driver_.blend(weight, weight == 1.f)
                              : engine_->BlendClips(weight, weight == 1.f);
}

void ActionPlayback::TickClipCues(const api::ClipPlaybackSample& sample, api::ManagedObjects& objects) {
    if (!clip_cues_)
        return;
    auto& playback = *clip_cues_;
    const auto& action = *playback.phase;
    for (std::size_t i = 0; i < action.cues.size(); ++i) {
        if (Ended() || status_.closing || pending_)
            return;
        const auto& cue = action.cues[i];
        const auto progress = cue.successor ? sample.loop_time : sample.start_time;
        if (playback.fired[i] || (cue.successor && !sample.loop_active) || progress < cue.normalized_time)
            continue;
        playback.fired[i] = true;
        try {
            if (cue.kind == NpcCueKind::Sound) {
                auto sound = clip_sound_ ? clip_sound_(cue.asset) : nullptr;
                if (!sound)
                    throw std::runtime_error("public action sound unavailable: " + cue.asset);
                const auto& path = cue.successor ? action.loop_path : action.start_path;
                const bool on_exit = std::filesystem::u8path(path).stem().u8string() == cue.stop_on_clip_exit;
                clip_sounds_.push_back({std::move(sound), playback.serial, cue.successor,
                                        on_exit ? cue.exit_fade_ms : -1});
            } else {
                if (!effect_services_)
                    throw std::runtime_error("public action effect services unavailable");
                auto* path = resources_.Text(cue.asset, objects);
                if (Ended() || status_.closing || pending_)
                    return;
                const auto serial = ++effect_serial_;
                auto request = effect_services_->CreateRequest("public action effect " + cue.asset);
                effects_.push_back({serial, cue.asset, std::move(request), 0, true});
                effects_.back().request->StartEntity(owner_.entity, owner_.entity, path, {},
                                                    {api::EffectPathMode::Resolved, false});
            }
        } catch (const std::exception& e) {
            if (cue.kind == NpcCueKind::Sound)
                status_.voice_error = e.what();
            else
                status_.effect_note = e.what();
        }
    }
    if (!sample.start_active && !playback.start_exited) {
        playback.start_exited = true;
        for (auto& request : clip_sounds_)
            if (request.serial == playback.serial && !request.successor && request.fade_ms >= 0)
                request.sound->Cancel(request.fade_ms);
        // One-shot independent clip transitioned into StandBy: hand control back to the
        // native exploration carrier and report settled successor.
        if (!action.loop_path.empty() && IsStandByName(action.loop_path) && status_.last && !status_.successor) {
            if (clip_driver_.stop)
                clip_driver_.stop(kClipFadeOutSeconds);
            else
                engine_->StopClips(kClipFadeOutSeconds);
            active_clip_path_.clear();
            active_clip_normalized_time_.reset();
            status_.successor = AutomaticSuccessor{status_.last->serial, 0, "StandBy", false, true, true};
            status_.completion_note = "independent clip returned to default state";
            RetireClipCues(false);
            return;
        }
    }
}

void ActionPlayback::RetireClipCues(bool model_ended) {
    for (auto& request : clip_sounds_)
        if (model_ended)
            request.sound->Cancel();
        else if (clip_cues_ && request.serial == clip_cues_->serial && request.fade_ms >= 0)
            request.sound->Cancel(request.fade_ms);
    if (model_ended)
        for (auto& entry : effects_)
            if (entry.from_clip)
                entry.request->Cancel();
    clip_cues_.reset();
}

void ActionPlayback::ServiceClipSounds(const api::WorldFrame& frame) {
    const bool current = OwnFrame(frame) && !Ended() && !status_.closing;
    for (auto i = clip_sounds_.begin(); i != clip_sounds_.end();) {
        i->sound->Service(current);
        if (!i->sound->Status().error.empty())
            status_.voice_error = i->sound->Status().error;
        if (i->sound->Status().closed)
            i = clip_sounds_.erase(i);
        else
            ++i;
    }
}

void ActionPlayback::CancelReadyEffect() {
    if (ready_effect_)
        ready_effect_->Cancel();
    ready_effect_ = nullptr;
    effect_intent_revision_.reset();
}
void ActionPlayback::ReplaceReadyEffect(const ReadyPose& pose, api::ManagedObjects& objects) {
    if (effect_intent_revision_ && *effect_intent_revision_ == intent_revision_)
        return;
    CancelReadyEffect();
    effect_intent_revision_ = intent_revision_;
    if (!pose.effect_path.available) {
        status_.effect_note = "ready effect source unread";
        return;
    }
    if (pose.effect_path.value.empty()) {
        status_.effect_note = "ready effect path empty in official config";
        return;
    }
    if (!effect_services_) {
        status_.effect_note = "ready effect services unavailable";
        return;
    }
    const auto revision = intent_revision_;
    try {
        const auto path = objects.NewStringUtf8(pose.effect_path.value.c_str());
        if (!path.call.returned || !path.object) {
            status_.effect_note = "ready effect path allocation failed";
            return;
        }
        if (Ended() || status_.closing || revision != intent_revision_)
            return;
        // Registered before Start: an official call may synchronously replace
        // the caller's action. Callback itself only writes its shared signals.
        const auto serial = ++effect_serial_;
        const auto prefix = "ready effect owner=" + std::to_string(owner_.generation) +
                            " request=" + std::to_string(serial) + " path=" + pose.effect_path.value + " ";
        auto request = effect_services_->CreateRequest(prefix);
        ready_effect_ = request.get();
        effects_.push_back({serial, pose.effect_path.value, std::move(request)});
        auto* submitted = ready_effect_;
        submitted->Start(owner_.entity, path.object);
        if (Ended() || status_.closing || revision != intent_revision_)
            submitted->Cancel();
    } catch (const std::exception& e) {
        status_.effect_note = std::string("ready effect: ") + e.what();
    }
}
void ActionPlayback::ServiceEffects(const api::WorldFrame& frame) {
    if (servicing_ || status_.closed)
        return;
    ServiceScope service(servicing_);
    CollectEffects(frame);
}
void ActionPlayback::CollectEffects(const api::WorldFrame& frame) {
    ServiceVoices(frame);
    ServiceClipSounds(frame);
    ServiceHitEffects(frame);
    if (Ended() || status_.closing)
        hit_inbox_->Close();
    hit_requests_.Retire(frame);
    ServiceRetirements(frame);
    if (program_ && (Ended() || OwnFrame(frame))) {
        if (Ended())
            program_->End();
        // A queued body replacement is resolved below. Do not submit old tail
        // instructions before that replacement has had a chance to retire it.
        const auto* layer = pending_ ? std::get_if<AnimatorState>(&pending_->request) : nullptr;
        program_->Service(!pending_ || (layer && layer->layer != 0));
    }
    if (effects_.empty())
        return;
    if (!frame.world || !frame.disposing.read.returned || frame.disposing.value)
        return;
    const bool other_action = pending_ && !std::holds_alternative<ReadyState>(pending_->request);
    if (Ended() || status_.closing || other_action || (ready_cancelled_ && !pending_))
        CancelReadyEffect();
    std::ostringstream note;
    for (auto it = effects_.begin(); it != effects_.end();) {
        if (it->from_clip && (Ended() || status_.closing))
            it->request->Cancel();
        it->request->Service();
        const auto& value = it->request->Status();
        note << " request=" << it->serial << " path=" << it->path << " id=" << value.reference.id
             << " submitted=" << value.submitted << " callbacks=" << value.completions
             << " loaded=" << value.loaded_completions << " foreign=" << value.foreign_completions
             << " cancel=" << value.cancelled << " remove_attempts=" << value.removal_attempts
             << " submit_exception=" << value.submit.exception << " remove_exception=" << value.removal.read.exception
             << " state_read=" << value.observation.state.read.returned << " state=" << value.observation.state.value
             << " closed=" << value.closed << " detail=" << value.detail << ";";
        if (value.closed) {
            if (ready_effect_ == it->request.get())
                ready_effect_ = nullptr;
            it = effects_.erase(it);
        } else
            ++it;
    }
    status_.effect_note = note.str();
}
void ActionPlayback::PrepareRetirements(const FreeStyleState& request) {
    if (request.retirements.empty())
        return;
    std::ostringstream tag;
    tag << "action exit entity=" << owner_.entity << " generation=" << owner_.generation
        << " action=" << intent_revision_ << " state=" << request.name << " ";
    const auto log = [&](const std::string& text) {
        if (effect_services_)
            effect_services_->Trace(tag.str() + text);
    };
    if (!effect_services_ || !effect_services_->HasExitEvents()) {
        log("registration service unavailable");
        return;
    }
    try {
        const auto revision = intent_revision_;
        std::vector<api::EffectRemovalSource> sources;
        for (const auto& value : request.retirements)
            sources.push_back(value.removal);
        action_exit_ = effect_services_->RegisterExit(owner_, request.name, sources);
        if (!action_exit_) {
            log("no registration produced");
            return;
        }
        if (revision != intent_revision_ || status_.closing) {
            retire_action_events_ = true;
            return;
        }
        retire_action_events_ = false;
        if (Ended()) {
            action_exit_->OwnerEnded();
            return;
        }
        action_exit_->Service();
        const auto& status = action_exit_->Status();
        for (const auto& error : status.errors)
            log(error);
        for (const auto& file : action_exit_->Files())
            log("registered=" + std::to_string(file.registration.call.returned) +
                " exception=" + std::to_string(file.registration.call.exception) + " " + file.error);
    } catch (const std::exception& e) {
        log(e.what());
    }
}
void ActionPlayback::RetireActionEvents() {
    if (action_exit_)
        retired_exits_.push_back(std::move(action_exit_));
    for (auto& value : retired_exits_) {
        if (Ended())
            value->OwnerEnded();
        else if (!value->Status().retirement_complete && !value->Status().identity_changed) {
            const bool first = !value->Status().closing;
            const auto result = value->Retire();
            if (effect_services_ && (first || !result.complete)) {
                std::ostringstream line;
                line << "action exit retirement entity=" << owner_.entity << " generation=" << owner_.generation
                     << " complete=" << result.complete << " registrations=" << value->Files().size();
                for (const auto& error : result.errors)
                    line << " error=" << error;
                effect_services_->Trace(line.str());
            }
        }
    }
    retire_action_events_ = false;
}
void ActionPlayback::ServiceRetirements(const api::WorldFrame& frame) {
    if (!Ended() && !OwnFrame(frame))
        return;
    if (Ended() || status_.closing || retire_action_events_)
        RetireActionEvents();
    if (action_exit_)
        action_exit_->Service();
    for (auto it = retired_exits_.begin(); it != retired_exits_.end();) {
        if (Ended())
            (*it)->OwnerEnded();
        if ((*it)->Close().complete)
            it = retired_exits_.erase(it);
        else
            ++it;
    }
}
}
