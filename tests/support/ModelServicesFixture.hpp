#pragma once
#include <hksr/framework/appearance/AppearanceProviders.hpp>
#include <hksr/model/ModelServices.hpp>
#include <hksr/model/ModelAccess.hpp>
#include <hksr/bindings/ModelServiceBindings.hpp>

// These fixtures have no official shader/cache implementation. Tests needing
// retained/unknown consumers inject a stateful observer explicitly.
class TestEmptyMaterialConsumers final : public hksr::api::MaterialConsumerDrain {
    hksr::api::MaterialDrainResult state_;

  public:
    hksr::api::MaterialDrainResult Arm(hksr::api::CharacterModelComponent *,
                                       const hksr::api::MaterialConsumerInput &) override {
        state_.phase = hksr::api::MaterialDrainPhase::Watching;
        return state_;
    }
    hksr::api::MaterialDrainResult CaptureBeforeRelease() override {
        state_.phase = hksr::api::MaterialDrainPhase::Captured;
        return state_;
    }
    hksr::api::MaterialDrainResult Observe() override {
        state_.phase = hksr::api::MaterialDrainPhase::Clear;
        return state_;
    }
    void OwnerEnded() override {}
    hksr::api::MaterialDrainResult CloseUnsubmitted() override {
        return Close();
    }
    hksr::api::MaterialDrainResult Close() override {
        state_.phase = hksr::api::MaterialDrainPhase::Closed;
        return state_;
    }
};

inline hksr::framework::AppearanceProviders TestAppearanceProviders(
    hksr::api::ReferenceMethods references, hksr::api::UnityLifetimeMethods lifetime = {},
    hksr::api::RendererMethods renderers = {}, hksr::api::EntityAccessMethods entities = {},
    hksr::api::ModelAccess models = hksr::api::ModelAccess({}),
    hksr::api::ArtAdmission admission = hksr::api::ArtAdmission({}),
    std::function<std::unique_ptr<hksr::api::MaterialConsumerDrain>()> consumers =
        [] { return std::make_unique<TestEmptyMaterialConsumers>(); }) {
    return {
        std::make_shared<hksr::api::ModelServices>(
            hksr::api::ModelServiceBindings{entities, std::move(models), std::move(admission), std::move(consumers)}),
        hksr::api::RendererAccess(std::move(renderers)),
        std::make_shared<hksr::api::UnityObjectResources>(references, lifetime)};
}
