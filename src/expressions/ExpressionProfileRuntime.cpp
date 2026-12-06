#include <hksr/framework/expressions/ExpressionProfileRuntime.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hksr::framework {
namespace {
bool Same(api::ModelBindingToken a, api::ModelBindingToken b) {
    return a.model == b.model && a.generation == b.generation;
}
bool Duration(float value) {
    return std::isfinite(value) && value >= 0;
}
} // namespace
ExpressionProfileRuntime::ExpressionProfileRuntime(std::shared_ptr<const ExpressionProfileInput> input,
                                                   std::unique_ptr<api::ActorExpressionProfile> native)
    : input_(std::move(input)), native_(std::move(native)) {
    if (!input_)
        throw std::invalid_argument("expression runtime input required");
    status_.choices = input_->choices;
    if (!native_) {
        status_.native.phase = api::ExpressionProfilePhase::Failed;
        status_.native.errors.push_back("expression profile provider unavailable");
    }
}
bool ExpressionProfileRuntime::RequestPose(const std::string &id, float transition, std::string &error) {
    if (!native_ || status_.closing || !Duration(transition)) {
        error = "expression request closing or transition invalid";
        return false;
    }
    const auto &choices = status_.choices;
    if (std::none_of(choices.begin(), choices.end(), [&](const auto &pose) { return pose.id == id; })) {
        error = "expression pose unavailable";
        return false;
    }
    status_.requested_pose = id;
    status_.requested_default = false;
    ++status_.revision;
    transition_ = transition;
    error.clear();
    return true;
}
bool ExpressionProfileRuntime::RequestDefault(float transition, std::string &error) {
    if (!native_ || status_.closing || !Duration(transition)) {
        error = "expression request closing or transition invalid";
        return false;
    }
    status_.requested_pose.clear();
    status_.requested_default = true;
    ++status_.revision;
    transition_ = transition;
    error.clear();
    return true;
}
void ExpressionProfileRuntime::PrepareResources() {
    if (!native_ || status_.closing || prepare_attempted_)
        return;
    prepare_attempted_ = true;
    status_.native = native_->Prepare(input_->native);
    resource_prepared_ = status_.native.phase == api::ExpressionProfilePhase::Prepared;
}
void ExpressionProfileRuntime::PrepareArt(void *art) {
    if (!input_->native.external_graph)
        return;
    PrepareResources();
    if (resource_prepared_)
        status_.native = native_->PrepareArt(art);
}
void ExpressionProfileRuntime::Service(std::optional<api::ExpressionProfileBinding> binding) {
    if (!native_ || status_.closed)
        return;
    if (status_.closing) {
        Close();
        return;
    }
    PrepareResources();
    if (!resource_prepared_)
        return;
    const bool can_apply_intent = binding.has_value();
    if (binding && (!Same(binding->model, model_) || binding->private_art != art_)) {
        if (model_.model)
            native_->SealBeforeRelease(model_);
        model_ = binding->model;
        art_ = binding->private_art;
        attempted_revision_ = 0;
        status_.applied_revision = 0;
        initialize_pending_ = true;
        status_.native = native_->Bind(std::move(*binding));
    } else {
        status_.native = native_->Observe();
    }
    if (input_->choices.empty()) {
        status_.choices.clear();
        for (const auto &id : status_.native.available_poses)
            status_.choices.push_back({id, id});
    }
    if (!can_apply_intent)
        return; // nullopt observes only, never Set/Reset/Seal.
    if ((status_.native.phase != api::ExpressionProfilePhase::Ready &&
         status_.native.phase != api::ExpressionProfilePhase::Uncertain) ||
        !model_.model)
        return;
    if (initialize_pending_ && status_.requested_default) {
        // A new private Graph already has its official default. Do not issue an
        // automatic Reset while merely initializing a saved default selection.
        attempted_revision_ = status_.revision;
        status_.applied_revision = status_.revision;
        initialize_pending_ = false;
        return;
    }
    initialize_pending_ = false;
    if (status_.revision == 0 || attempted_revision_ == status_.revision)
        return;
    attempted_revision_ = status_.revision; // A failed native write is not retried next frame.
    status_.native = status_.requested_default ? native_->Reset(transition_)
                                               : native_->SetPose(status_.requested_pose, transition_);
    if (status_.native.native_returned)
        status_.applied_revision = status_.revision;
}
void ExpressionProfileRuntime::SealBeforeRelease(api::ModelBindingToken token) {
    if (native_)
        native_->SealBeforeRelease(token);
    if (Same(token, model_)) {
        model_ = {};
        art_ = nullptr;
    }
}
void ExpressionProfileRuntime::OwnerEnded() {
    status_.closing = true;
    model_ = {};
    art_ = nullptr;
    if (native_)
        native_->OwnerEnded();
}
bool ExpressionProfileRuntime::Close() {
    if (status_.closed)
        return true;
    status_.closing = true;
    model_ = {};
    art_ = nullptr;
    if (!native_) {
        status_.closed = true;
        return true;
    }
    status_.native = native_->Close();
    status_.closed = status_.native.phase == api::ExpressionProfilePhase::Closed;
    return status_.closed;
}
} // namespace hksr::framework
