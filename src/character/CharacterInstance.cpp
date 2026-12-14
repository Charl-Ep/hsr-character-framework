#include <hksr/framework/character/CharacterInstance.hpp>
#include <hksr/model/ModelAccess.hpp>
#include <stdexcept>
#include <algorithm>
#include "SkinEventPreparation.hpp"

namespace hksr::framework {
CharacterInstance::CharacterInstance(api::GameWorld *world, const CharacterPackage &package,
                                     std::shared_ptr<const ModelAssetInput> payload, std::string look_source,
                                     CharacterMethods methods,
                                     api::PresentationContext::EntityEventFactory events, VisualRoot root,
                                     std::shared_ptr<api::CharacterSkin> skin,
                                     std::shared_ptr<const ExpressionProfileInput> expression,
                                     std::string expression_error)
    : world_(world), skin_(std::move(skin)), configuration_factory_(std::move(methods.configuration)),
      events_ready_(std::move(methods.events_ready)), appearance_providers_(std::move(methods.appearance)),
      entities_(appearance_providers_.models->Entities()), npc_(skin_ ? methods.create_skin(skin_) : methods.create()) {
    if (!world_)
        throw std::invalid_argument("character creation epoch requires its owner world");
    if (!npc_)
        throw std::invalid_argument("character creation factory returned no session");
    avatar_id_ = package.avatar_id;
    outfit_factory_ = std::move(methods.outfit);
    if (package.UsesExplorationCarrier()) {
        api::ExplorationCarrierConfig carrier;
        carrier.archetype = package.archetype;
        carrier.shoes_type = package.shoes_type;
        carrier.foot_scale = package.foot_scale;
        carrier.controller = (payload && payload->exploration_controller) ? *payload->exploration_controller
                                                                          : package.controller;
        if (carrier.controller.mode == api::ExplorationControllerMode::Template &&
            carrier.controller.bundle_file.empty() && !methods.exploration_controller_template.empty()) {
            carrier.controller.bundle_file = methods.exploration_controller_template;
        }
        default_shoes_type_ = package.shoes_type;
        exploration_carrier_ = std::move(carrier);
    }
    if (package.source == SourceKind::External && (!package.appearance || !payload))
        throw std::invalid_argument("external source requires its appearance and preloaded payload");
    if (package.source == SourceKind::Official && payload)
        throw std::invalid_argument("official source does not consume an external payload");
    if (package.expression_profile || expression || !expression_error.empty()) {
        const bool native_official =
            expression &&
            ((!expression->native.official_talk_asset.empty() && expression->native.graph_asset.empty() &&
              expression->native.poses.empty() && !expression->native.external_graph) ||
             !expression->native.custom_full_poses.empty());
        if (!expression_error.empty())
            status_.errors.push_back("expression profile: " + expression_error);
        else if (!native_official && (!package.appearance || package.construction == ConstructionKind::StoryActor ||
                                      package.construction == ConstructionKind::BattleActor))
            status_.errors.push_back("expression profile needs this instance's private appearance");
        else if (!expression)
            status_.errors.push_back("preloaded expression profile input unavailable");
        else {
            try {
                auto native = methods.expression_profile ? methods.expression_profile() : nullptr;
                expression_ = std::make_unique<ExpressionProfileRuntime>(std::move(expression), std::move(native));
            } catch (const std::exception &error) {
                status_.errors.push_back(std::string("expression profile: ") + error.what());
            }
        }
    }
    if (payload && !package.direct_visual) {
        alternate_ = std::make_unique<NpcModels>(*npc_, world_, payload, appearance_providers_);
        alternate_->SetEnabled(false);
    }
    if (package.construction == ConstructionKind::StoryActor) {
        if (!package.appearance || package.source != SourceKind::Official || payload)
            throw std::invalid_argument("independent story actor requires an official model source");
        direct_config_ = package.appearance->character_config;
        direct_roots_ = appearance_providers_.objects->CreateRoots();
        if (events && !skin_)
            events_ = events(*npc_, world_);
    } else if (package.appearance && !package.direct_visual) {
        appearance_ =
            std::make_unique<NpcAppearance>(*npc_, world_, *package.appearance, std::move(payload), root,
                                            std::move(look_source), appearance_providers_, expression_.get());
        if (events)
            events_ = events(*npc_, world_);
        else
            status_.errors.push_back("appearance event supplementation service not supplied");
    }
}
bool CharacterInstance::PrepareSkinBaseline(const api::WorldFrame& frame, AppearanceServices appearance) {
    if (!skin_ || skin_events_ready_)
        return true;
    if (frame.world != world_ || !frame.disposing.read.returned || frame.disposing.value)
        return false;
    const auto& creation = npc_->Status();
    api::EntityToken token{};
    for (const auto& entity : creation.entities)
        if (entity.token.entity == creation.factory.entity && !entity.disposed)
            token = entity.token;
    if (!token.entity || creation.removal_requested || creation.closed)
        return false;
    if (!configuration_factory_ || !events_ready_)
        throw std::runtime_error("skin event configuration service unavailable");
    if (!skin_model_type_) {
        const auto type = appearance_providers_.models->ComponentType(appearance.assets.objects);
        if (!type.call.returned || !type.object)
            throw std::runtime_error("skin baseline model Type unavailable");
        if (!direct_roots_)
            direct_roots_ = appearance_providers_.objects->CreateRoots();
        direct_handles_.push_back(0);
        direct_handles_.back() = direct_roots_->Keep(type.object);
        if (!direct_roots_->Status(direct_handles_.back()).ready)
            throw std::runtime_error("skin baseline model Type retention failed");
        skin_model_type_ = type.object;
    }
    const auto model = entities_.Component(token.entity, skin_model_type_);
    if (!model.call.returned)
        throw std::runtime_error("skin baseline model component unreadable");
    bool ready = false;
    if (model.object) {
        const auto complete =
            api::ModelLoadCompleted(appearance_providers_.models->Models().Read(
                static_cast<api::CharacterModelComponent*>(model.object)));
        if (!complete.read.returned)
            throw std::runtime_error("skin baseline model load state unreadable");
        ready = complete.value;
    }
    if (!detail::PrepareSkinEventInputs(
            skin_configuration_, [&] { return ready && events_ready_(token, world_); },
            skin_->Status().adventure_event_files, [this, token] { return configuration_factory_(token, world_); }))
        return false;
    skin_events_ready_ = true;
    status_.event_preparation_attempted = true;
    return true;
}
void CharacterInstance::Create(const api::NpcCreateInput& input) {
    if (input.world != world_)
        throw std::invalid_argument("character creation world differs from its owner");
    npc_->Create(input);
}
void CharacterInstance::Create(const api::StoryCreateInput& input) {
    if (input.world != world_)
        throw std::invalid_argument("character creation world differs from its owner");
    npc_->Create(input);
}
void CharacterInstance::Create(const api::BattleActorCreateInput& input) {
    if (input.world != world_)
        throw std::invalid_argument("character creation world differs from its owner");
    npc_->Create(input);
}
void CharacterInstance::Create(api::VisualActorCreateInput input, AppearanceServices services,
                               const std::string& prefab) {
    if (input.world != world_)
        throw std::invalid_argument("character creation world differs from its owner");
    direct_visual_ = std::make_unique<PrivateVisual>(*appearance_providers_.objects);
    const auto prepared = direct_visual_->Prepare(services.assets.objects, services.scene, services.assets.arrays,
                                                  services.visuals, prefab, VisualRoot::Prefab);
    if (!prepared.complete)
        throw std::runtime_error(prepared.errors.empty() ? "direct visual preparation failed" : prepared.errors.front());
    input.model_root = direct_visual_->Status().art;
    input.staging_root = direct_visual_->Status().staging;
    direct_visual_->BeginSupply();
    npc_->Create(input);
}
void CharacterInstance::Create(api::VisualActorCreateInput input, AppearanceServices services,
                               const Appearance& appearance, VisualRoot root, const ModelAssetInput* payload) {
    if (input.world != world_)
        throw std::invalid_argument("character creation world differs from its owner");
    direct_appearance_ = std::make_unique<AppearanceModel>(appearance_providers_, expression_.get());
    auto& model = *direct_appearance_;
    model.Prepare(services.assets, services.scene, services.visuals, services.config, appearance, root, payload,
                  services.local_bundles, services.art_assembly);
    const auto& status = model.Status();
    if (!status.prepared) {
        for (const auto* errors : {&status.errors, &model.Visual().preparation.errors, &status.discovery.result.errors,
                                  &status.resources.result.errors, &status.publication.errors})
            if (!errors->empty())
                throw std::runtime_error(errors->front());
        throw std::runtime_error("independent character model preparation failed");
    }
    input.model_root = model.Visual().art;
    input.staging_root = model.Visual().staging;
    input.before_model_attach = [&model](auto* component) { model.BeginDirect(component); };
    input.world_capsule = appearance.body_collider;
    auto carrier = exploration_carrier_;
    if (carrier) {
        if (const auto setting_shoes = model.ActiveShoesType(); setting_shoes && !setting_shoes->empty())
            carrier->shoes_type = *setting_shoes;
        applied_shoes_type_ = carrier->shoes_type;
    }
    input.exploration_carrier = std::move(carrier);
    input.report_optional_error = [this](const auto& error) { status_.errors.push_back(error); };
    npc_->Create(input);
    model.FinishDirect(npc_->Status().create_returned);
    for (const auto& error : model.Status().errors)
        status_.errors.push_back(error);
}
void CharacterInstance::ResetSecondaryMotionAfterPlacement() const {
    if (direct_appearance_)
        direct_appearance_->ResetSecondaryMotionAfterPlacement();
}
const std::vector<PackageSettingState>* CharacterInstance::PackageSettings() const {
    return direct_appearance_ ? &direct_appearance_->PackageSettings() : nullptr;
}
const SegmentContactStatus* CharacterInstance::ContactStatus() const {
    if (direct_appearance_ && direct_appearance_->Status().segment_contact)
        return &*direct_appearance_->Status().segment_contact;
    return nullptr;
}
void CharacterInstance::SetPackageSetting(std::string_view id, const PackageSettingValue& value) {
    if (!direct_appearance_)
        throw std::runtime_error("character has no private Art package settings");
    direct_appearance_->SetPackageSetting(id, value);
    if (exploration_carrier_) {
        const std::string desired = direct_appearance_->ActiveShoesType().value_or(default_shoes_type_);
        if (!desired.empty() && desired != applied_shoes_type_) {
            if (npc_->SetShoesType(desired))
                applied_shoes_type_ = desired;
        }
    }
}
void CharacterInstance::Remove() {
    npc_->Remove();
    if (events_)
        events_->RequestClose();
    if (appearance_)
        appearance_->RequestClose();
    if (alternate_)
        alternate_->RequestClose();
}
void CharacterInstance::SetExplorationInputsEnabled(bool enabled) {
    status_.exploration_inputs_enabled = enabled;
    if (enabled) {
        status_.alternate_payload_enabled = false;
        if (alternate_)
            alternate_->SetEnabled(false);
    }
    if (appearance_)
        appearance_->SetEnabled(enabled && AlternatePayloadDetached());
    // Re-enable only AFTER the private Art has actually been adopted below.
    if (events_)
        events_->SetEnabled(false);
}
void CharacterInstance::SetAlternatePayloadEnabled(bool enabled) {
    status_.alternate_payload_enabled = enabled;
    if (enabled)
        SetExplorationInputsEnabled(false);
    if (alternate_)
        alternate_->SetEnabled(enabled && ExplorationInputsDetached());
}
void CharacterInstance::SetExplorationEventsEnabled(bool enabled) {
    status_.exploration_events_enabled = enabled;
    if (!enabled && events_)
        events_->SetEnabled(false);
}
bool CharacterInstance::AlternatePayloadDetached() const {
    return !alternate_ || alternate_->InputsDetached();
}
bool CharacterInstance::ExplorationInputsDetached() const {
    return (!appearance_ || appearance_->InputsDetached()) && (!events_ || events_->InputsDetached());
}
bool CharacterInstance::RequestExpression(const ExpressionSelection &selection, std::string &error) {
    if (!expression_) {
        error = "expression profile unavailable for this instance";
        return false;
    }
    const bool accepted = selection.pose
                              ? expression_->RequestPose(*selection.pose, selection.transition_seconds, error)
                              : expression_->RequestDefault(selection.transition_seconds, error);
    if (accepted)
        pending_expression_restore_.reset();
    return accepted;
}
std::optional<api::ExpressionProfileBinding> CharacterInstance::NativeExpressionBinding(const api::EntityToken& owner,
                                                                                        AppearanceServices& services) {
    auto seal_current = [&] {
        if (native_expression_model_) {
            expression_->SealBeforeRelease({native_expression_model_, native_expression_generation_});
            native_expression_model_ = nullptr;
            native_expression_art_ = nullptr;
        }
    };
    if (!owner.entity || !appearance_providers_.models || !appearance_providers_.objects) {
        seal_current();
        return std::nullopt;
    }
    const auto current = entities_.Read(owner.entity);
    if (!current.loaded.read.returned || !current.loaded.value || !current.owner_world.read.returned ||
        current.owner_world.value != world_) {
        seal_current();
        return std::nullopt;
    }
    if (!native_expression_model_type_) {
        const auto type = appearance_providers_.models->ComponentType(services.assets.objects);
        if (!type.call.returned || !type.object)
            return std::nullopt;
        if (!direct_roots_)
            direct_roots_ = appearance_providers_.objects->CreateRoots();
        direct_handles_.push_back(0);
        direct_handles_.back() = direct_roots_->Keep(type.object);
        if (!direct_roots_->Status(direct_handles_.back()).ready) {
            direct_handles_.pop_back();
            return std::nullopt;
        }
        native_expression_model_type_ = type.object;
    }
    const auto component = entities_.Component(owner.entity, native_expression_model_type_);
    if (!component.call.returned || !component.object) {
        seal_current();
        return std::nullopt;
    }
    auto* model = static_cast<api::CharacterModelComponent*>(component.object);
    const auto& models = appearance_providers_.models->Models();
    const auto state = models.Read(model);
    const auto complete = api::ModelLoadCompleted(state);
    if (!complete.read.returned || !complete.value || !state.changing.read.returned || state.changing.value) {
        seal_current();
        return std::nullopt;
    }
    const auto art = models.Art(model);
    if (!art.read.returned || !art.value) {
        seal_current();
        return std::nullopt;
    }
    if (model != native_expression_model_ || art.value != native_expression_art_) {
        seal_current();
        native_expression_model_ = model;
        native_expression_art_ = art.value;
        ++native_expression_generation_;
    }
    const auto generation = native_expression_generation_;
    return api::ExpressionProfileBinding{
        {model, generation},
        art.value,
        [this, model, art_ptr = art.value, generation] {
            if (status_.closed || expression_owner_ended_ || native_expression_model_ != model ||
                native_expression_art_ != art_ptr || native_expression_generation_ != generation)
                return false;
            const auto live_art = appearance_providers_.models->Models().Art(model);
            return live_art.read.returned && live_art.value == art_ptr;
        },
        true};
}
void CharacterInstance::Service(const api::WorldFrame &frame, AppearanceServices services,
                                api::AnimationInputTypes types) {
    if (status_.closed)
        return;
    const auto& npc = npc_->Status();
    api::EntityToken owner{};
    for (const auto& receipt : npc.entities)
        if (receipt.token.entity == npc.factory.entity)
            owner = receipt.token;
    const bool gone =
        npc.closed || (owner.entity && (api::TrackedEntities().IsDisposed(owner) ||
                                        api::TrackedEntities().Current(owner.entity).generation != owner.generation));
    const bool own_frame = frame.world == world_ && frame.disposing.read.returned && !frame.disposing.value;
    if (outfit_ && (gone || (own_frame && npc.removal_requested)))
        outfit_->Close(!gone);
    if (!outfit_attempted_ && avatar_id_ && outfit_factory_ && owner.entity && !gone && !npc.removal_requested &&
        own_frame) {
        const auto current = entities_.Read(owner.entity);
        if (current.loaded.read.returned && current.loaded.value && current.owner_world.read.returned &&
            current.owner_world.value == world_) {
            outfit_attempted_ = true;
            try {
                outfit_ = outfit_factory_();
                outfit_->Prepare(owner.entity, avatar_id_);
                for (const auto& error : outfit_->Status().errors)
                    status_.errors.push_back("outfit: " + error);
            } catch (const std::exception& e) {
                status_.errors.push_back(std::string("outfit: ") + e.what());
            }
        }
    }
    // Each subsystem makes its own ownership/argument checks. An unavailable
    // event file does not suppress geometry or prevent official NPC disposal.
    // Retirement calls run before entity disposal; native/GC draining continues
    // afterward, including later worlds without old-world method calls.
    if (events_)
        events_->Service(frame);
    if (appearance_)
        appearance_->SetEnabled(status_.exploration_inputs_enabled && AlternatePayloadDetached());
    if (appearance_)
        appearance_->Service(frame, services);
    if (alternate_) {
        alternate_->SetEnabled(status_.alternate_payload_enabled && ExplorationInputsDetached());
        alternate_->Service(frame, services.assets, services.scene);
    }
    bool expression_closed = !expression_ || expression_->Status().closed;
    if (expression_) {
        if (gone || npc.removal_requested) {
            native_expression_model_ = nullptr;
            native_expression_art_ = nullptr;
            if (!expression_owner_ended_) {
                expression_owner_ended_ = true;
                expression_->OwnerEnded();
            }
            if (gone || !npc.create_started)
                expression_closed = expression_->Close(); // never gates private Art retirement above
            else
                expression_closed = false;
        } else if (own_frame) {
            const auto *active = direct_appearance_ ? direct_appearance_.get() :
                                 appearance_ ? appearance_->Active() : nullptr;
            const auto binding =
                (direct_appearance_ || appearance_)
                    ? (active ? active->ExpressionBinding() : std::nullopt)
                    : NativeExpressionBinding(owner, services);
            const auto restore = [&] {
                if (!pending_expression_restore_)
                    return;
                if (!pending_expression_restore_->pose) {
                    pending_expression_restore_.reset();
                    return;
                }
                if (expression_->Status().choices.empty() &&
                    expression_->Status().native.phase != api::ExpressionProfilePhase::Failed)
                    return;
                const auto selected = *pending_expression_restore_;
                pending_expression_restore_.reset();
                std::string error;
                if (!RequestExpression(selected, error))
                    status_.errors.push_back("expression restore: " + error);
            };
            restore();
            expression_->Service(binding);
            restore();
        }
    }
    if (events_ && status_.exploration_inputs_enabled && status_.exploration_events_enabled &&
        !npc_->Status().removal_requested && frame.world == world_ && frame.disposing.read.returned &&
        !frame.disposing.value) {
        const auto* visual = appearance_ ? appearance_->Active() : nullptr;
        if (!direct_config_.empty()) {
            if (!status_.event_preparation_attempted) {
                status_.event_preparation_attempted = true;
                try {
                    auto keep = [&](api::ObjectResult result) {
                        if (!result.call.returned || !result.object)
                            throw std::runtime_error("independent event input unavailable");
                        direct_handles_.push_back(0);
                        direct_handles_.back() = direct_roots_->Keep(result.object);
                        if (!direct_roots_->Status(direct_handles_.back()).ready)
                            throw std::runtime_error("independent event input retention failed");
                        return result.object;
                    };
                    auto* path = keep(services.assets.objects.NewStringUtf8(direct_config_.c_str()));
                    auto* config = keep(services.config.Load(path));
                    events_->Prepare(types, services.config.Read(config).event_paths);
                } catch (const std::exception& e) {
                    status_.errors.push_back(e.what());
                }
            }
            if (events_->Status().prepared) {
                events_->SetEnabled(true);
                events_->Service(frame);
            }
        }
        if (visual && visual->Slot().adopted && visual->Slot().supply.returned && visual->Inputs().Character().ready) {
            if (!status_.event_preparation_attempted) {
                status_.event_preparation_attempted = true;
                events_->Prepare(types, visual->Inputs().Character().data.event_paths);
            }
            events_->SetEnabled(true);
            events_->Service(frame);
        }
    }
    npc_->Service(frame);
    const bool actor_closed = !npc_->Status().create_started || npc_->Status().closed;
    bool direct_visual_closed = !direct_visual_;
    if (direct_visual_ && actor_closed && npc_->Status().removal_requested) {
        direct_visual_->OwnerEnded();
        direct_visual_closed = direct_visual_->Close(services.visuals).complete;
    }
    bool direct_appearance_closed = !direct_appearance_;
    if (direct_appearance_ && actor_closed && npc_->Status().removal_requested) {
        direct_appearance_->OwnerGone();
        direct_appearance_closed = direct_appearance_->Close(services.visuals).complete;
    }
    if (outfit_ && npc_->Status().closed)
        outfit_->Close(false);
    const bool skin_configuration_closed =
        !skin_configuration_ || !npc_->Status().closed || skin_configuration_->Close();
    bool direct_closed = true;
    if (npc_->Status().closed && direct_roots_)
        for (auto id : direct_handles_)
            direct_closed = direct_roots_->Release(id).complete && direct_closed;
    status_.closed = direct_closed && direct_visual_closed && direct_appearance_closed && skin_configuration_closed &&
                     ((direct_visual_ || direct_appearance_) ? actor_closed : npc_->Status().closed) &&
                     expression_closed && (!outfit_ || outfit_->Status().closed) &&
                     (!appearance_ || appearance_->Status().closed) &&
                     (!events_ || events_->Status().closed) && (!alternate_ || alternate_->Status().closed);
}
}
