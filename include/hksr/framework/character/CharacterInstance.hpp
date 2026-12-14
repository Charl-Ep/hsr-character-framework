#pragma once
#include <hksr/framework/appearance/NpcAppearance.hpp>
#include <hksr/presentation/events/NpcEventSupplement.hpp>
#include <hksr/framework/appearance/NpcModels.hpp>
#include <hksr/model/CharacterOutfit.hpp>
#include <hksr/model/CharacterSkin.hpp>
#include <hksr/model/ActorVisualConfiguration.hpp>
#include <hksr/presentation/PresentationContext.hpp>
#include <hksr/framework/expressions/ExpressionProfileRuntime.hpp>
#include "CharacterRestoreState.hpp"

namespace hksr::framework {
struct CharacterMethods {
    api::PresentationContext::EntityFactory create;
    AppearanceProviders appearance;
    std::function<std::unique_ptr<api::CharacterOutfit>()> outfit;
    api::PresentationContext::NpcInputFactory prepare;
    std::function<std::unique_ptr<api::EntityCreationSession>(std::shared_ptr<api::CharacterSkin>)> create_skin;
    std::function<std::unique_ptr<api::ActorVisualConfiguration>(api::EntityToken, api::GameWorld*)> configuration;
    std::function<bool(api::EntityToken, api::GameWorld*)> events_ready;
    std::function<std::unique_ptr<api::ActorExpressionProfile>()> expression_profile = {};
    std::string exploration_controller_template;
};
struct CharacterInstanceStatus {
    bool exploration_inputs_enabled = true;
    bool exploration_events_enabled = true;
    bool alternate_payload_enabled = false;
    bool event_preparation_attempted = false;
    bool closed = false;
    std::vector<std::string> errors;
};
// One owned actor creation epoch and its model/event consumers. Factory Art can
// be supplemented by independent private Art and an optional external payload.
// NpcModels may overlay alternate official Art, never concurrently with the
// private Appearance registration on the same model.
// Source/asset lookup, saved intentions, action-domain changes and UI remain
// separate consumers. This is not an automatic runtime bootstrap.
class CharacterInstance {
  public:
    CharacterInstance(api::GameWorld *world, const CharacterPackage &package,
                      std::shared_ptr<const ModelAssetInput> payload, std::string npc_look_source,
                      CharacterMethods methods, api::PresentationContext::EntityEventFactory events,
                      VisualRoot root = VisualRoot::UniqueAnimator,
                      std::shared_ptr<api::CharacterSkin> skin = {},
                      std::shared_ptr<const ExpressionProfileInput> expression = {},
                      std::string expression_error = {});
    bool PrepareSkinBaseline(const api::WorldFrame &, AppearanceServices);
    void Create(const api::NpcCreateInput& input);
    void Create(const api::StoryCreateInput& input);
    void Create(const api::BattleActorCreateInput& input);
    void Create(api::VisualActorCreateInput, AppearanceServices, const std::string& prefab);
    void Create(api::VisualActorCreateInput, AppearanceServices, const Appearance&, VisualRoot,
                const ModelAssetInput*);
    void Remove(); // intent only
    // Used by the action-domain coordinator before/after a whole-model change.
    // Only this framework's appearance/event supplements, NOT official actions.
    void SetExplorationInputsEnabled(bool enabled);
    // During restoration, adopt private Art first, then the official baseline
    // event arrays, and only then add this framework's event supplements.
    void SetExplorationEventsEnabled(bool enabled);
    bool ExplorationInputsDetached() const;
    // Whole-model coordinator selects this only AFTER the alternate model
    // loads. It overlays that official Art; it does not substitute Player Art.
    void SetAlternatePayloadEnabled(bool enabled);
    bool AlternatePayloadDetached() const;
    void Service(const api::WorldFrame& frame, AppearanceServices services, api::AnimationInputTypes event_types);
    const CharacterInstanceStatus& Status() const {
        return status_;
    }
    const api::EntityCreationStatus& Creation() const {
        return npc_->Status();
    }
    void ResetSecondaryMotionAfterPlacement() const;
    const std::vector<PackageSettingState>* PackageSettings() const;
    const SegmentContactStatus* ContactStatus() const;
    void SetPackageSetting(std::string_view id, const PackageSettingValue& value);
    const NpcAppearance* AppearanceConsumer() const {
        return appearance_.get();
    }
    const api::NpcEventSupplement* Events() const {
        return events_.get();
    }
    const NpcModels* AlternatePayload() const {
        return alternate_.get();
    }
    const api::CharacterOutfitStatus* Outfit() const {
        return outfit_ ? &outfit_->Status() : nullptr;
    }
    ExpressionProfileRuntime *Expression() {
        return expression_.get();
    }
    const ExpressionProfileRuntime *Expression() const {
        return expression_.get();
    }
    bool RequestExpression(const ExpressionSelection &, std::string &error);
    void RestoreExpression(ExpressionSelection value) {
        pending_expression_restore_ = std::move(value);
    }

  private:
    api::GameWorld* world_;
    std::shared_ptr<api::CharacterSkin> skin_;
    decltype(CharacterMethods::configuration) configuration_factory_;
    decltype(CharacterMethods::events_ready) events_ready_;
    std::unique_ptr<api::ActorVisualConfiguration> skin_configuration_;
    bool skin_events_ready_ = false;
    void* skin_model_type_ = nullptr;
    AppearanceProviders appearance_providers_;
    const api::EntityAccess& entities_;
    std::unique_ptr<api::EntityCreationSession> npc_;
    std::string direct_config_;
    std::unique_ptr<api::ManagedRoots> direct_roots_;
    std::vector<api::ManagedRootId> direct_handles_;
    // Reverse destruction keeps callback owners alive until their consumers
    // are gone. Explicit Service closure is still required before destruction.
    std::unique_ptr<ExpressionProfileRuntime> expression_; // outlives all private Art release callbacks
    bool expression_owner_ended_ = false;
    std::optional<ExpressionSelection> pending_expression_restore_;
    void* native_expression_model_type_ = nullptr;
    api::CharacterModelComponent* native_expression_model_ = nullptr;
    void* native_expression_art_ = nullptr;
    std::uint64_t native_expression_generation_ = 0;
    std::optional<api::ExpressionProfileBinding> NativeExpressionBinding(const api::EntityToken& owner,
                                                                         AppearanceServices& services);
    std::unique_ptr<NpcAppearance> appearance_;
    std::unique_ptr<PrivateVisual> direct_visual_;
    std::unique_ptr<AppearanceModel> direct_appearance_;
    std::optional<api::ExplorationCarrierConfig> exploration_carrier_;
    std::string default_shoes_type_;
    std::string applied_shoes_type_;
    std::unique_ptr<api::NpcEventSupplement> events_;
    std::unique_ptr<NpcModels> alternate_;
    std::uint32_t avatar_id_ = 0;
    bool outfit_attempted_ = false;
    std::function<std::unique_ptr<api::CharacterOutfit>()> outfit_factory_;
    std::unique_ptr<api::CharacterOutfit> outfit_;
    CharacterInstanceStatus status_;
};
}
