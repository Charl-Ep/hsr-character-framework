#pragma once
#include "ExpressionProfile.hpp"
#include <cstdint>
#include <optional>

namespace hksr::framework {
struct ExpressionProfileStatus {
    api::ExpressionProfileResult native;
    std::vector<ExpressionPoseChoice> choices;
    std::uint64_t revision = 0, applied_revision = 0;
    std::string requested_pose;
    bool requested_default = true, closing = false, closed = false;
};
// Per-actor leaf owner. Native resources remain independent of body/appearance
// capability failures. A selection is an intent, not a lock against game events.
class ExpressionProfileRuntime {
  public:
    ExpressionProfileRuntime(std::shared_ptr<const ExpressionProfileInput>,
                             std::unique_ptr<api::ActorExpressionProfile>);
    bool RequestPose(const std::string &, float transition_seconds, std::string &error);
    bool RequestDefault(float transition_seconds, std::string &error);
    void Service(std::optional<api::ExpressionProfileBinding> current_binding = std::nullopt);
    void PrepareArt(void *private_art);
    void SealBeforeRelease(api::ModelBindingToken);
    void OwnerEnded();
    // Must not gate PrivateVisual retirement: keep servicing the native Art
    // owner even when expression resources are waiting for its actual end.
    bool Close();
    const ExpressionProfileStatus &Status() const {
        return status_;
    }

  private:
    void PrepareResources();
    std::shared_ptr<const ExpressionProfileInput> input_;
    std::unique_ptr<api::ActorExpressionProfile> native_;
    api::ModelBindingToken model_{};
    void *art_ = nullptr;
    bool prepare_attempted_ = false, resource_prepared_ = false, initialize_pending_ = false;
    std::uint64_t attempted_revision_ = 0;
    float transition_ = .15f;
    ExpressionProfileStatus status_;
};
} // namespace hksr::framework
