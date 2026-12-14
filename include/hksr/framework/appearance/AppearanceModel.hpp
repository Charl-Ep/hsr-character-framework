#pragma once
#include <hksr/framework/appearance/ArtSlot.hpp>
#include <hksr/framework/appearance/AppearanceProviders.hpp>
#include <hksr/framework/appearance/AppearanceTypes.hpp>
#include <hksr/model/ModelRelease.hpp>
#include <hksr/framework/appearance/AppearanceInputs.hpp>
#include <hksr/framework/assets/ModelTargets.hpp>
#include <hksr/control/LookSupport.hpp>
#include <hksr/animation/ActorExpressionProfile.hpp>
#include <map>
#include <optional>

namespace hksr::framework {
class ExpressionProfileRuntime;
struct AppearanceModelStatus {
    ModelTargetReceipt discovery;
    ModelAssetReceipt resources;
    BindingResult publication, restoration, cleanup;
    WeaponDefaultsResult weapons;
    api::MaterialDrainResult material_consumers;
    api::ArtSecondaryMotionResult secondary_motion;
    std::optional<SegmentContactStatus> segment_contact;
    std::vector<std::string> errors;
    bool started = false, prepared = false, has_payload = false;
    bool payload_sealed = false, payload_detached = false, closing = false, closed = false;
};
// One private visual incarnation, not an entity or an animation controller.
// Prepare -> optional PrepareLookSupport -> Submit. Submit polls partial-Add
// rollback before admission; it does not make a failed optional feature a mesh
// failure. Event supplementation is owned at NPC/consumer, not Art, lifetime.
// The source hierarchy and private payload share one explicit retirement owner.
// Use instead of ModelEpoch on this model; all methods are engine-thread-only.
class AppearanceModel {
  public:
    explicit AppearanceModel(AppearanceProviders services,
                             ExpressionProfileRuntime *expression = nullptr);
    AppearanceModel(const AppearanceModel &) = delete;
    AppearanceModel& operator=(const AppearanceModel&) = delete;
    void Prepare(ModelAssetServices services, const api::SceneObjects& scene, const api::VisualObjects& visuals,
                 const api::AdventureConfig& config, const Appearance& source, VisualRoot root,
                 const ModelAssetInput* payload, const api::LocalAssetBundle::Factory& bundles = {},
                 const api::ArtAssemblySession::Factory& art_assembly = {});
    void PrepareLookSupport(api::LookSupportServices services, const std::string& npc_prefab_path,
                            const api::LookSupport::Factory& factory);
    void Submit(api::ManagedObjects& objects, api::CharacterModelComponent* model);
    void BeginDirect(api::CharacterModelComponent* model);
    void FinishDirect(bool attached);
    void SetPackageSetting(std::string_view id, const PackageSettingValue& value);
    const std::vector<PackageSettingState>& PackageSettings() const { return settings_; }
    std::optional<std::string> ActiveShoesType() const;
    void ResetSecondaryMotionAfterPlacement();
    void OwnerGone();  // actual model/entity lifetime ended, not a failed request
    void Superseded(); // replacement only: no permission to destroy adopted Art
    BindingResult Close(const api::VisualObjects &visuals);
    std::optional<api::ExpressionProfileBinding> ExpressionBinding() const;
    const AppearanceModelStatus &Status() const {
        return status_;
    }
    const PrivateVisualStatus& Visual() const {
        return visual_.Status();
    }
    const ArtSlotStatus& Slot() const {
        return slot_.Status();
    }
    const AppearanceInputs& Inputs() const {
        return inputs_;
    }
    const api::LookSupportStatus& Look() const;

  private:
    static void Before(const api::ModelReleaseEvent&, void*);
    static void Failure(const api::ModelReleaseEvent&, const char*, void*) noexcept;
    void Seal() noexcept;
    bool ArmConsumers(api::CharacterModelComponent* model);
    AppearanceProviders services_;
    const api::ArtAdmission& admission_;
    const api::RendererAccess& renderers_;
    PrivateVisual visual_;
    ModelTargets targets_;
    ModelAssets assets_;
    AppearanceInputs inputs_;
    std::unique_ptr<api::LookSupport> look_;
    std::unique_ptr<api::MaterialConsumerDrain> material_consumers_;
    std::unique_ptr<api::ArtSecondaryMotion> secondary_motion_;
    std::vector<api::SegmentContactBinding> segment_contacts_;
    std::vector<std::function<void()>> segment_resets_;
    void StopSegmentContact() noexcept;
    void ReportSegmentContact(const char*);
    std::optional<api::VisualObjects> part_objects_;
    struct SettingBinding {
        std::vector<std::string> toggle_renderers;
        std::vector<std::string> toggle_off_renderers;
        std::string toggle_shoes_type;
        std::string toggle_off_shoes_type;
        std::vector<std::vector<std::string>> choice_renderers;
        std::vector<std::string> choice_shoes_types;
        std::vector<std::pair<void*, std::int32_t>> positive_shapes;
        std::vector<std::pair<void*, std::int32_t>> negative_shapes;
    };
    struct BoundAngleBlendShape {
        AngleBlendShapeDriver driver;
        std::vector<std::pair<void*, std::int32_t>> targets;
    };
    std::vector<PackageSettingState> settings_;
    std::vector<SettingBinding> setting_bindings_;
    std::map<std::string, bool> applied_renderer_visibility_;
    std::vector<TwistBoneDriver> twist_drivers_;
    std::vector<FollowerBoneDriver> follower_drivers_;
    std::vector<BoundAngleBlendShape> angle_shape_drivers_;
    std::vector<DampedOscillatorDriver> oscillator_drivers_;
    void ApplyBlendShapeAt(std::size_t index);
    void ApplyRendererVisibility(bool strict);
    bool consumer_arm_attempted_ = false;
    bool direct_ = false;
    ExpressionProfileRuntime *expression_ = nullptr; // actor owner outlives all private Art incarnations
    ArtSlot slot_;                                   // callback dependencies above outlive slot_
    AppearanceModelStatus status_;
};
} // namespace hksr::framework
