#include <hksr/framework/presentation/playback/ActionPlayback.hpp>
#include <hksr/framework/presentation/playback/NpcActionResolver.hpp>
#include <hksr/model/ModelAccess.hpp>
#include "../audio/ActorVoicePlayer.hpp"
#include "ExpressionPlayer.hpp"
#include <stdexcept>
#include <utility>
#include <cmath>

namespace hksr::framework {
namespace {
std::unique_ptr<api::ActorAnimationSession> RequireSession(api::EntityToken owner,
                                                           std::unique_ptr<api::ActorAnimationSession> session) {
    if (!session || session->Owner().entity != owner.entity || session->Owner().generation != owner.generation)
        throw std::invalid_argument("action session belongs to another entity epoch");
    return session;
}
}
ActionPlayback::ActionPlayback(api::EntityToken owner, api::GameWorld* world,
                               std::unique_ptr<api::ActorAnimationSession> engine,
                               std::shared_ptr<const api::PresentationEffects> effects,
                               const api::ComponentConfig* text)
    : owner_(owner), world_(world), engine_(RequireSession(owner, std::move(engine))), entities_(engine_->Entities()),
      models_(engine_->Models()), actions_(engine_->Control()), inputs_(engine_->Inputs()),
      resources_(engine_->Resources()), animation_requests_(owner, world, *engine_),
      expressions_(std::make_unique<detail::ExpressionPlayer>(owner, world, *engine_)),
      hit_requests_(owner, world, *engine_, animation_requests_),
      hit_inbox_(std::make_shared<HitInbox>(owner.generation)), text_(std::move(text)),
      effect_services_(std::move(effects)) {
    if (!owner.entity || !owner.generation || !world)
        throw std::invalid_argument("action playback requires its owned entity epoch");
    voice_player_ = std::make_unique<detail::ActorVoicePlayer>(api::EntityOrigin{owner_, world_}, [this] {
        return !status_.closing && !status_.closed && !Ended();
    });
    hit_requests_.ConfigureReturn([this](bool body, const api::WorldFrame& frame, api::ManagedObjects& objects) {
        return ResolveHitReturn(body, frame, objects);
    });
}
ActionPlayback::~ActionPlayback() {
    hit_inbox_->Close();
}
std::shared_ptr<const AnimationRequestStatus> ActionPlayback::QueueExpression(std::string state, float transition) {
    return expressions_->Submit(std::move(state), transition);
}
void ActionPlayback::ReleaseExpression(std::uint64_t serial) {
    expressions_->Release(serial);
}
api::Observed<bool> ActionPlayback::InspectState(void* animator, const std::string& name, int layer,
                                                 api::ManagedObjects& objects) const {
    if (!animator || name.empty() || layer < 0 || status_.closing || status_.closed || Ended())
        return {};
    const auto hash = actions_.StateHash(resources_.Text(name, objects));
    if (!hash.read.returned || Ended())
        return {false, hash.read};
    auto value = actions_.HasState(animator, layer, hash.value);
    if (Ended())
        return {};
    return value;
}
api::AnimationParameterResult ActionPlayback::SetAnimationParameter(const api::AnimationParameter& parameter,
                                                                    api::AnimationParameterPropagation propagation) {
    if (status_.closing || status_.closed || Ended() || api::TrackedEntities().IsRetiring(owner_))
        throw std::logic_error("animation parameter owner ended");
    return engine_->SetParameter(world_, parameter, propagation);
}
void ActionPlayback::BeginActionIntent() {
    ++intent_revision_;
    completion_.reset();
    status_.completion_pending = false;
    status_.successor.reset();
}
void ActionPlayback::ReleasePendingAction() {
    if (pending_) {
        pending_->outcome = ActionOutcome::Cancelled;
        status_.last = std::move(pending_);
        pending_.reset();
    }
    status_.pending = false;
}
void ActionPlayback::TakeBodyControl(BodyTakeover takeover) {
    secondary_ending_ = true;
    CancelPose(takeover == BodyTakeover::Hit ? "body hit replaced pose" : "pose replaced by animation request");
    if (takeover == BodyTakeover::Hit)
        animation_requests_.Cancel();
    BeginActionIntent();
    ReleasePendingAction();
    ready_cancelled_ = retire_action_events_ = true;
    if (takeover == BodyTakeover::Hit) {
        if (visual_)
            visual_->body_suspended = true;
    } else
        visual_cancelled_ = true;
    program_playback_.reset();
    program_preparing_ = program_intent_ = program_return_ = 0;
    if (program_)
        program_->InterruptAction(); // persistent contexts and task scopes stay owned
    presentation_.Abandon();
    SyncPresentation();
}
std::uint64_t ActionPlayback::Queue(ActionRequest request) {
    if (status_.closing)
        throw std::logic_error("action playback already closing");
    secondary_ending_ = true;
    const auto* layer = std::get_if<AnimatorState>(&request);
    hit_requests_.ReplaceLayer(layer ? layer->layer : 0);
    if (!layer || layer->layer == 0 || (pending_ && pending_->task_owned))
        CancelPose("pose request superseded");
    animation_requests_.Cancel(layer ? layer->layer : 0);
    BeginActionIntent();
    status_.completion_note.clear();
    ActionReceipt value;
    value.serial = ++status_.latest_serial;
    value.request = std::move(request);
    pending_ = std::move(value);
    status_.pending = true;
    return status_.latest_serial;
}
std::shared_ptr<const AnimationRequestStatus> ActionPlayback::QueueAnimation(AnimationCommand command) {
    if (status_.closing)
        throw std::logic_error("action playback already closing");
    const bool follows = command.track && !command.track->force && animation_requests_.HasTrack(command.layer);
    auto ticket = animation_requests_.Submit(command);
    if (follows)
        return ticket;
    hit_requests_.ReplaceLayer(command.layer);
    if (command.layer == 0)
        TakeBodyControl(BodyTakeover::Animation);
    return ticket;
}
std::shared_ptr<const HitRequestStatus> ActionPlayback::QueueHit(HitCommand command) {
    if (status_.closing)
        throw std::logic_error("action playback already closing");
    const bool body = bool(command.body);
    // Validate before changing the current body's ownership. Additive hits do
    // not cancel the receiver's ongoing action or its task/event scope.
    auto result = hit_requests_.Submit(std::move(command));
    secondary_ending_ = true;
    if (body)
        TakeBodyControl(BodyTakeover::Hit);
    return result;
}
void ActionPlayback::CancelPending(bool interrupt_presentation) {
    secondary_ending_ = true;
    hit_inbox_->CancelPending();
    hit_requests_.Cancel();
    received_hit_.reset();
    resolved_hit_.reset();
    previous_hit_.reset();
    hit_policy_animator_ = nullptr;
    CancelPose("pose request cancelled");
    pose_animator_ = nullptr;
    animation_requests_.Cancel();
    expressions_->Cancel();
    ++intent_revision_;
    if (interrupt_presentation) {
        presentation_.Interrupt();
        LeaveProgram();
        SyncPresentation();
    }
    visual_cancelled_ = true;
    ready_cancelled_ = true;
    retire_action_events_ = true;
    completion_.reset();
    status_.completion_pending = false;
    status_.successor.reset();
    ReleasePendingAction();
}
void ActionPlayback::PrepareTaskPlayback() {
    CancelPending(false);
    // Program-to-program continuation retains its scene through ordinary
    // CancelPending(false). Only a task handoff ends that old action clock.
    const bool action = program_playback_ || program_preparing_ || program_intent_ || program_return_;
    program_playback_.reset();
    program_preparing_ = program_intent_ = program_return_ = 0;
    if (action && program_)
        program_->InterruptAction();
}
bool ActionPlayback::Ended() const {
    return api::TrackedEntities().IsDisposed(owner_) ||
           api::TrackedEntities().Current(owner_.entity).generation != owner_.generation;
}
bool ActionPlayback::OwnFrame(const api::WorldFrame& frame) const {
    return frame.world == world_ && frame.disposing.read.returned && !frame.disposing.value;
}
void ActionPlayback::Complete(const api::WorldFrame& frame, api::ManagedObjects& objects) {
    if (!completion_ || frame.sequence <= completion_->boundary)
        return;
    const auto revision = intent_revision_;
    const auto tracking = *completion_;
    try {
        const auto component = resources_.Component(api::AnimationComponent::Model, objects);
        if (revision != intent_revision_ || Ended())
            return;
        if (!component.call.returned || !component.object)
            throw std::runtime_error("completion model unavailable");
        const auto model = models_.Read(static_cast<api::CharacterModelComponent*>(component.object));
        if (revision != intent_revision_ || Ended())
            return;
        if (!model.animator.read.returned || !model.changing.read.returned)
            throw std::runtime_error("completion Animator unavailable");
        if (model.changing.value || model.animator.value != tracking.animator) {
            completion_.reset();
            status_.completion_note = "model changed; old completion cancelled";
            return;
        }
        const auto current = actions_.CurrentState(model.animator.value, tracking.layer);
        if (revision != intent_revision_ || Ended())
            return;
        const auto transition = actions_.InTransition(model.animator.value, tracking.layer);
        if (revision != intent_revision_ || !completion_)
            return;
        if (!current.read.returned || !transition.read.returned)
            throw std::runtime_error("completion state/transition read failed");
        if (Ended()) {
            completion_.reset();
            return;
        }
        if (current.short_name_hash == completion_->hash || current.full_path_hash == completion_->hash) {
            completion_->observed = true;
            if (presentation_enabled_) {
                presentation_.Observe(current.normalized_time);
                SyncPresentation();
            }
        }
        if (transition.value) {
            status_.completion_note = "official transition owns successor; observing its destination";
            return;
        }
        if (completion_->following_official ||
            (current.short_name_hash != completion_->hash && current.full_path_hash != completion_->hash)) {
            if (completion_->observed) {
                completion_->following_official = true;
                const auto destination = CompletionState();
                const auto idle = destination.empty() ? api::Observed<int>{}
                                                      : actions_.StateHash(resources_.Text(destination, objects));
                if (revision != intent_revision_ || Ended() || !completion_)
                    return;
                if (idle.read.returned &&
                    (current.short_name_hash == idle.value || current.full_path_hash == idle.value)) {
                    status_.successor = AutomaticSuccessor{tracking.serial, 0, destination, false, true};
                    status_.completion_note = "official controller returned to configured battle initial state";
                } else if (!current.loop && (!std::isfinite(current.normalized_time) || current.normalized_time < 1)) {
                    status_.completion_note = "official intermediate successor retained; observing destination";
                    return;
                } else if (text_) {
                    const int identity = current.full_path_hash ? current.full_path_hash : current.short_name_hash;
                    const auto name = resources_.StateName(model.animator.value, identity, actions_, *text_);
                    if (revision != intent_revision_ || Ended() || !completion_)
                        return;
                    const auto after = models_.Read(static_cast<api::CharacterModelComponent*>(component.object));
                    if (revision != intent_revision_ || Ended() || !completion_)
                        return;
                    if (!after.animator.read.returned || !after.changing.read.returned || after.changing.value ||
                        after.animator.value != tracking.animator) {
                        completion_.reset();
                        status_.completion_note = "model changed during successor read; old observation cancelled";
                        return;
                    }
                    if (name.read.returned && !name.utf8.empty()) {
                        status_.successor = AutomaticSuccessor{tracking.serial, 0, name.utf8, false, true, true};
                        status_.completion_note = "official successor resolved from current Animator; no replay";
                    } else
                        status_.completion_note = "official successor retained; name unread: " + name.error;
                } else
                    status_.completion_note = "official state changed; successor retained; name reader unavailable";
                completion_.reset();
                presentation_.Abandon();
            }
            return;
        }
        completion_->observed = true;
        if (current.loop) {
            if (!presentation_.PendingCues())
                completion_.reset();
            status_.completion_note = "looping state retained";
            return;
        }
        const auto threshold = presentation_enabled_ ? presentation_.CompletionTime() : 1;
        if (!std::isfinite(current.normalized_time) || current.normalized_time < threshold)
            return;
        if (CompletionState().empty()) {
            // Exploration owns its transitions. Keep observing a completed
            // clip until the controller reaches its successor; never invent
            // an idle or replay the body merely to update the saved intent.
            status_.completion_note = "completed clip retained; observing official successor";
            return;
        }
        const bool return_idle = !presentation_enabled_ || presentation_.ReturnToIdle();
        if (presentation_enabled_) {
            presentation_.Complete();
            SyncPresentation();
        }
        const auto state = CompletionState();
        completion_.reset();
        if (!return_idle) {
            status_.completion_note = "authored completion retains final pose";
            return;
        }
        const auto next = Queue(FreeStyleState{state});
        status_.successor = AutomaticSuccessor{tracking.serial, next, state, false};
        status_.completion_note = "completed non-loop state; returning to current presentation idle";
    } catch (const std::exception& e) {
        completion_.reset();
        status_.completion_note = e.what();
    }
}
void* ActionPlayback::ClipAnimator(api::ManagedObjects& objects) {
    const auto component = resources_.Component(api::AnimationComponent::Model, objects);
    if (!component.call.returned || !component.object)
        throw std::runtime_error("own model unavailable");
    const auto model = models_.Read(static_cast<api::CharacterModelComponent*>(component.object));
    if (!model.changing.read.returned || !model.animator.read.returned)
        throw std::runtime_error("current model/Animator observation unavailable");
    return model.changing.value ? nullptr : model.animator.value;
}
void ActionPlayback::Service(const api::WorldFrame& frame, bool ready, api::ManagedObjects& objects,
                             double playback_rate) {
    if (servicing_ || status_.closing || status_.closed)
        return;
    ServiceScope service(servicing_);
    const auto boundary_intent = intent_revision_;
    CollectEffects(frame);
    if (status_.closing || status_.closed || boundary_intent != intent_revision_)
        return;
    if (Ended()) {
        CancelPose("pose owner ended");
        animation_requests_.Cancel({}, "animation owner ended");
        expressions_->Cancel();
        if (pending_) {
            pending_->outcome = ActionOutcome::OwnerEnded;
            status_.last = std::move(pending_);
            pending_.reset();
        }
        status_.pending = false;
        return;
    }
    if (!OwnFrame(frame)) {
        CancelPose("pose owner world left");
        animation_requests_.Cancel({}, "animation owner world left");
        expressions_->Cancel();
        return;
    }
    resources_.Drain();
    void* clip_animator = nullptr;
    std::string clip_model_error;
    if (independent_clips_ && ready) {
        try {
            clip_animator = ClipAnimator(objects);
            const auto sample = clip_driver_.advance ? clip_driver_.advance(clip_animator, playback_rate)
                                                     : engine_->AdvanceClips(clip_animator, playback_rate);
            if (!sample.available) {
                active_clip_normalized_time_.reset();
                RetireClipCues(true);
            } else {
                if (sample.start_active && std::isfinite(sample.start_time) && sample.start_time >= 0.0)
                    active_clip_normalized_time_ = static_cast<float>(sample.start_time);
                else
                    active_clip_normalized_time_.reset();
                const auto mixed = ApplyClipTransition(sample);
                if (!pending_)
                    TickClipCues(mixed, objects);
            }
        } catch (const std::exception& e) {
            if (!clip_animator)
                clip_model_error = e.what();
            status_.completion_note = e.what();
        }
    }
    if (!ready)
        return;
    if (program_ && program_->Restoring()) {
        program_->Service();
        if (program_->Restoring() && program_->Status().issues.empty()) {
            if (pending_) {
                pending_->detail = "visual context restoring";
                status_.last = *pending_;
            }
            return;
        }
    }
    ServiceSecondaryLayers(frame.sequence);
    TickProgram(frame, objects);
    hit_requests_.CollectReceipts();
    if (received_hit_ && received_hit_->playback->accepted && !received_hit_->playback->cancelled &&
        received_hit_->playback->error.empty())
        previous_hit_ = PreviousHit{received_hit_->resolved.decision.state, received_hit_->resolved.frame};
    hit_inbox_->Service(
        [&](const HitInput& input) {
            return hit_resolver_ ? hit_resolver_(input) : ResolveIncomingHit(input, frame, objects);
        },
        [this](HitCommand command) {
            auto receipt = QueueHit(std::move(command));
            if (resolved_hit_) {
                received_hit_ = ReceivedHit{*resolved_hit_, receipt};
                resolved_hit_.reset();
            }
            return receipt;
        },
        [&](const HitInput& input) { return ReceiveHitEffects(input, frame, objects); });
    if (ready_ && !pending_) {
        try {
            const auto component = resources_.Component(api::AnimationComponent::Model, objects);
            if (!component.call.returned || !component.object)
                throw std::runtime_error("ready model unavailable");
            const auto model = models_.Read(static_cast<api::CharacterModelComponent*>(component.object));
            if (Ended()) {
                ready_.reset();
                return;
            }
            if (!model.animator.read.returned || !model.changing.read.returned)
                throw std::runtime_error("ready model unread");
            if (model.changing.value || model.animator.value != ready_->animator || ready_cancelled_) {
                CancelPose("ready pose model changed or cancelled");
                ReleaseReady(model.animator.value);
            } else {
                const auto style = resources_.Component(api::AnimationComponent::FreeStyle, objects);
                void* style_obj = (style.call.returned && style.object) ? style.object : nullptr;
                if (!Ended())
                    TickReady(model.animator.value, style_obj, frame, objects);
            }
        } catch (const std::exception& e) {
            CancelPose(e.what());
            status_.ready_note = e.what();
            ready_cancelled_ = true;
        }
    }
    if (visual_ && !pending_) {
        try {
            const auto component = resources_.Component(api::AnimationComponent::Model, objects);
            if (!component.call.returned || !component.object)
                throw std::runtime_error("visual model unavailable");
            const auto model = models_.Read(static_cast<api::CharacterModelComponent*>(component.object));
            if (Ended()) {
                visual_.reset();
                return;
            }
            if (!model.animator.read.returned || !model.changing.read.returned)
                throw std::runtime_error("visual model read failed");
            if (model.changing.value || model.animator.value != visual_->animator) {
                CancelPose("reaction model changed");
                ReleaseVisual(model.animator.value);
                status_.visual_note = "model changed; visual ownership ended";
            } else if (visual_cancelled_)
                YieldVisualBody(model.animator.value);
            else if (visual_->body_suspended && hit_control_ && !OwnsVisualState()) {
                ReleaseVisual(model.animator.value);
                status_.visual_note = "receiver visual source ended during body hit";
            } else {
                const auto style = resources_.Component(api::AnimationComponent::FreeStyle, objects);
                void* style_obj = (style.call.returned && style.object) ? style.object : nullptr;
                if (!Ended())
                    TickVisual(model.animator.value, style_obj, frame, objects);
            }
        } catch (const std::exception& e) {
            CancelPose(e.what());
            status_.visual_note = e.what();
            visual_cancelled_ = true;
        }
    }
    hit_requests_.Service(frame, ready, objects, playback_rate);
    if (received_hit_ && !received_hit_->voice_sent && received_hit_->playback->accepted &&
        !received_hit_->playback->cancelled && received_hit_->playback->error.empty()) {
        received_hit_->voice_sent = true;
        const auto& decision = received_hit_->resolved.decision;
        if (decision.kind == HitKind::Additive || decision.kind == HitKind::Airborne)
            PlayVoice(api::VoiceCue::LightHit, decision.state);
    }
    if (program_ && observed_model_revision_ != program_->OwnedModelRevision()) {
        observed_model_revision_ = program_->OwnedModelRevision();
        animation_requests_.OwnedModelChanged();
        CancelVoices();
    }
    animation_requests_.Service(frame, ready, objects);
    expressions_->Service(frame, objects);
    if (!pending_ && completion_) {
        Complete(frame, objects);
        status_.completion_pending = completion_.has_value();
    }
    if (!pending_)
        return;
    auto receipt = std::move(*pending_);
    pending_.reset();
    status_.pending = false;
    const auto revision = intent_revision_;
    void* receipt_animator = nullptr;
    auto wait = [&](const char* reason) {
        receipt.outcome = ActionOutcome::Waiting;
        receipt.detail = reason;
    };
    try {
        resources_.RetainOwner();
        const auto entity = entities_.Read(owner_.entity);
        if (!entity.owner_world.read.returned || entity.owner_world.value != world_ || !entity.loaded.read.returned)
            throw std::runtime_error("owned entity world/loading observation unavailable");
        if (!entity.loaded.value)
            wait("entity loading");
        else if (Ended())
            receipt.outcome = ActionOutcome::OwnerEnded;
        else {
            void* animator = nullptr;
            const auto* npc = std::get_if<NpcMotion>(&receipt.request);
            const auto* state = std::get_if<AnimatorState>(&receipt.request);
            const auto* free_state = std::get_if<FreeStyleState>(&receipt.request);
            const bool independent_return = independent_clips_ && free_state != nullptr;
            const bool independent = (npc && independent_clips_) || independent_return;
            std::optional<FreeStyleState> program_body;
            if (const auto* selected = std::get_if<ProgramAction>(&receipt.request)) {
                if (!program_ || !presentation_enabled_)
                    throw std::runtime_error("visual program unavailable in this action domain");
                program_body = FreeStyleState{program_->ResolveAction(selected->program, selected->action).state};
                free_state = &*program_body;
            }
            if (std::holds_alternative<BattleIdle>(receipt.request)) {
                if (!presentation_enabled_)
                    throw std::runtime_error("battle idle requires the battle domain");
                program_body = FreeStyleState{CurrentIdle()};
                free_state = &*program_body;
            }
            const auto* visual = std::get_if<VisualState>(&receipt.request);
            const auto* ready_state = std::get_if<ReadyState>(&receipt.request);
            bool secondary = false;
            if (independent) {
                if (!clip_model_error.empty())
                    throw std::runtime_error(clip_model_error);
                animator = clip_animator;
                if (!animator)
                    wait("model/Animator loading");
            } else if (!npc || visual_ || ready_) {
                const auto component = resources_.Component(api::AnimationComponent::Model, objects);
                if (!component.call.returned || !component.object)
                    throw std::runtime_error("own model unavailable");
                const auto model = models_.Read(static_cast<api::CharacterModelComponent*>(component.object));
                if (!model.changing.read.returned || !model.animator.read.returned)
                    throw std::runtime_error("current model/Animator observation unavailable");
                if (model.changing.value || !model.animator.value)
                    wait("model/Animator loading");
                else {
                    animator = model.animator.value;
                    receipt_animator = animator;
                    receipt.initialized = inputs_.AnimatorInitialized(animator);
                    if (!receipt.initialized.read.returned)
                        throw std::runtime_error("Animator initialization observation unavailable");
                    if (!receipt.initialized.value) {
                        animator = nullptr;
                        wait("Animator initialization");
                    }
                }
            }
            if ((npc && !independent && !visual_ && !ready_) || animator) {
                if (!npc && !independent && !visual && !ready_state) {
                    const auto& name = state ? state->name : free_state->name;
                    if (name.empty() || name.find('\0') != std::string::npos)
                        throw std::runtime_error("invalid animation state name");
                    receipt.hash = actions_.StateHash(resources_.Text(name, objects));
                    if (!receipt.hash.read.returned)
                        throw std::runtime_error("official state hash failed");
                    receipt.has_state = actions_.HasState(animator, state ? state->layer : 0, receipt.hash.value);
                    if (!receipt.has_state.read.returned)
                        throw std::runtime_error("current Animator state query failed");
                    if (!receipt.has_state.value) {
                        const bool resolve = state ? state->resolve_layer : free_state->resolve_layer;
                        if (resolve)
                            secondary = PlaySecondaryLayers(animator, receipt.hash.value,
                                                            state ? state->normalized_time : free_state->normalized_start,
                                                            frame.sequence, objects, receipt.call);
                        if (secondary)
                            receipt.outcome = ActionOutcome::Returned;
                        else
                            receipt.outcome = ActionOutcome::StateAbsent;
                    }
                }
                if (receipt.outcome != ActionOutcome::StateAbsent && !secondary) {
                    void* style = nullptr;
                    if (!state && !independent) {
                        const auto component = resources_.Component(api::AnimationComponent::FreeStyle, objects);
                        if (component.call.returned && component.object)
                            style = component.object;
                        else if (npc)
                            throw std::runtime_error("own FreeStyle executor unavailable");
                    }
                    // A read can enter managed code; don't write after a
                    // synchronous disposal notification from that code.
                    if (Ended())
                        receipt.outcome = ActionOutcome::OwnerEnded;
                    else if (status_.closing || revision != intent_revision_)
                        receipt.outcome = ActionOutcome::Cancelled;
                    else {
                        // Only a body action replaces the lifetime. Selecting a
                        // face layer must not retire body effects.
                        const bool program_ready = PrepareProgram(receipt);
                        if (program_ready && (!state || state->layer == 0)) {
                            RetireActionEvents();
                            if (free_state && program_preparing_ != receipt.serial && revision == intent_revision_ &&
                                !Ended() && !status_.closing)
                                PrepareRetirements(*free_state);
                        }
                        if (Ended() || status_.closing || revision != intent_revision_)
                            receipt.outcome = ActionOutcome::Cancelled;
                        else if (program_ready) {
                            if (!ready_state && ready_ && (!state || state->layer == 0))
                                ReleaseReady(animator);
                            if (ready_state)
                                StartReady(*ready_state, animator, style, frame, objects, receipt);
                            else if (visual)
                                StartVisual(*visual, animator, style, frame, objects, receipt);
                            else {
                                if (visual_ && (!state || state->layer == 0))
                                    YieldVisualBody(animator);
                                if (Ended() || status_.closing || revision != intent_revision_)
                                    receipt.outcome = ActionOutcome::Cancelled;
                                else {
                                    if (independent_return) {
                                        if (clip_driver_.stop)
                                            clip_driver_.stop(0.25f);
                                        else
                                            engine_->StopClips(0.25f);
                                        RetireClipCues(false);
                                        active_clip_path_.clear();
                                        active_clip_normalized_time_.reset();
                                        receipt.call = {true, 0};
                                    } else if (independent) {
                                        PlayClipAction(*npc, animator);
                                        active_clip_path_.clear();
                                        active_clip_normalized_time_.reset();
                                        receipt.call = {true, 0};
                                    } else if (npc) {
                                        auto id = npc->id;
                                        if (npc->package) {
                                            if (!npc->definition || npc->definition->id != npc->package->package_id)
                                                throw std::runtime_error("NPC action package definition is unavailable: " + npc->package->package_id);
                                            const auto found = npc->definition->actions.find(npc->package->action_key);
                                            if (found == npc->definition->actions.end())
                                                throw std::runtime_error("NPC action package key is unavailable: " + npc->package->action_key);
                                            if (!read_npc_motions_)
                                                throw std::runtime_error("owned NPC action source reader is unavailable");
                                            if (!npc_source_ || npc_style_ != style) {
                                                auto source = read_npc_motions_(style);
                                                if (Ended() || status_.closing || revision != intent_revision_)
                                                    throw std::runtime_error("NPC action owner changed during source query");
                                                npc_source_ = std::move(source);
                                                npc_style_ = style;
                                            }
                                            const auto& action = found->second;
                                            const auto* previous = status_.last && status_.last->outcome == ActionOutcome::Returned
                                                                       ? std::get_if<NpcMotion>(&status_.last->request)
                                                                       : nullptr;
                                            receipt.npc_ending = action.ending && previous &&
                                                                 previous->package == npc->package && !status_.last->npc_ending;
                                            const auto& phase = receipt.npc_ending ? *action.ending
                                                                                  : static_cast<const NpcActionPhase&>(action);
                                            try {
                                                id = ResolveNpcAction(phase, *npc_source_);
                                            } catch (...) {
                                                InvalidateNpcMotionSource(); // a later explicit request may refresh a partial read
                                                throw;
                                            }
                                            receipt.resolved_npc_motion = id;
                                        }
                                        receipt.call = actions_.PlayNpcMotion(style, id);
                                    }
                                    else if (state) {
                                        if (state->transition_duration > 0.f && actions_.HasCrossFade())
                                            receipt.call = actions_.CrossFade(
                                                animator, receipt.hash.value, state->transition_duration, state->layer,
                                                state->normalized_time);
                                        else
                                            receipt.call = actions_.PlayAnimator(animator, receipt.hash.value,
                                                                                 state->layer, state->normalized_time);
                                    }
                                    else
                                        receipt.call = PlayBodyState(
                                            animator, style, receipt.hash.value,
                                            free_state->normalized_transition_duration,
                                            free_state->normalized_start);
                                    receipt.outcome =
                                        receipt.call.returned ? ActionOutcome::Returned : ActionOutcome::CallFailed;
                                }
                            }
                            if (receipt.call.returned && presentation_enabled_ && !npc && !independent && !visual &&
                                (!state || state->layer == 0) && revision == intent_revision_ && !Ended()) {
                                // A program with phase contexts owns phase selection.
                                // Otherwise retain the profile's phase-only policy
                                // for the resolved body; the program still owns its
                                // sequence, completion destination and resource exits.
                                if (std::holds_alternative<ProgramAction>(receipt.request) && program_ &&
                                    program_->OwnsPhases())
                                    presentation_.Interrupt();
                                else if (ready_state && ready_state->actions &&
                                         ready_state->pose < ready_state->actions->poses.size())
                                    presentation_.Begin(ready_state->actions->poses[ready_state->pose].state);
                                else if (state || free_state)
                                    presentation_.Begin(state ? state->name : free_state->name);
                                SyncPresentation();
                            }
                            if (receipt.call.returned && revision == intent_revision_ && !Ended() && !status_.closing)
                                CommitProgram(receipt, animator, frame.sequence);
                            if (receipt.outcome == ActionOutcome::Returned && !visual &&
                                (!state || state->layer == 0))
                                receipt.accepted_effect = NormalBodyAccepted{};
                            if (receipt.call.returned && !npc && !independent && !visual && !ready_state &&
                                (!state || state->layer == 0) && revision == intent_revision_ && !Ended() &&
                                !program_playback_ &&
                                ((state ? state->name : free_state->name) != CompletionState() ||
                                 presentation_.PendingCues()) &&
                                (!free_state || !free_state->controller_observed)) {
                                completion_ =
                                    Completion{animator, receipt.hash.value, state ? state->layer : 0, frame.sequence,
                                               false,    receipt.serial};
                                status_.completion_pending = true;
                            }
                        }
                    }
                }
            }
        }
    } catch (const std::exception& error) {
        receipt.outcome = Ended()                                             ? ActionOutcome::OwnerEnded
                          : (status_.closing || revision != intent_revision_) ? ActionOutcome::Cancelled
                                                                              : ActionOutcome::Unavailable;
        receipt.detail = error.what();
    } catch (...) {
        receipt.outcome = Ended()                                             ? ActionOutcome::OwnerEnded
                          : (status_.closing || revision != intent_revision_) ? ActionOutcome::Cancelled
                                                                              : ActionOutcome::Unavailable;
        receipt.detail = "unknown action playback failure";
    }
    // A callback may have queued a newer intent. Never overwrite it with the
    // command just completed, including a still-waiting older command.
    if (receipt.outcome == ActionOutcome::Waiting) {
        if (!status_.closing && revision == intent_revision_)
            pending_ = receipt;
        else
            receipt.outcome = ActionOutcome::Cancelled;
    }
    if (program_ && (program_preparing_ == receipt.serial || program_return_ == receipt.serial) &&
        receipt.outcome != ActionOutcome::Waiting && receipt.outcome != ActionOutcome::Returned)
        LeaveProgram();
    if (status_.successor && status_.successor->serial == receipt.serial)
        status_.successor->returned = receipt.outcome == ActionOutcome::Returned;
    if (receipt.outcome != ActionOutcome::Returned || status_.closing || revision != intent_revision_ || Ended())
        receipt.accepted_effect.reset();
    PoseResult(receipt, receipt_animator);
    status_.last = std::move(receipt);
    status_.pending = pending_.has_value();
    resources_.Drain();
}
api::CallResult ActionPlayback::PlayBodyState(void* animator, void* style, int hash, float transition, float start) {
    if (style)
        return actions_.PlayFreeStyleState(style, hash, transition, start);
    if (transition > 0.f && actions_.HasCrossFade())
        return actions_.CrossFade(animator, hash, transition, 0, start);
    return actions_.PlayAnimator(animator, hash, 0, start);
}
bool ActionPlayback::Close(const api::WorldFrame& frame) {
    status_.closing = true;
    expressions_->BeginClose();
    CancelPending();
    CancelHitEffects();
    if (program_)
        program_->End();
    if (servicing_ || (!Ended() && !OwnFrame(frame)))
        return false;
    ServiceScope service(servicing_);
    // Close has no object allocator. Cancelled hit leases only use retained
    // components; ServiceEffects drains them before the session is released.
    CancelReadyEffect();
    RetireClipCues(true);
    CollectEffects(frame);
    ServiceSecondaryLayers(frame.sequence);
    // Entity retirement already owns Art teardown. Do not call its old Animator.
    visual_.reset();
    ready_.reset();
    const bool inputs_closed = engine_->Close();
    status_.closed = inputs_closed && voice_player_->Drained() && clip_sounds_.empty() &&
                     secondary_layers_.empty() && hit_requests_.Drained() && hit_effects_.empty() && effects_.empty() &&
                     !action_exit_ && retired_exits_.empty() && (!program_ || program_->Drained());
    return status_.closed;
}
}
