#include <hksr/framework/appearance/AppearanceModel.hpp>
#include <hksr/model/SegmentContact.hpp>
#include <hksr/model/ModelRelease.hpp>
#include <algorithm>
#include <stdexcept>
#include <hksr/framework/expressions/ExpressionProfileRuntime.hpp>

namespace hksr::framework {
AppearanceModel::AppearanceModel(AppearanceProviders services,
                                 ExpressionProfileRuntime *expression)
    : services_(std::move(services)), admission_(services_.models->Admission()), renderers_(services_.renderers),
      visual_(*services_.objects), targets_(*services_.objects), assets_(renderers_, services_.objects),
      inputs_(*services_.objects), material_consumers_(services_.models->CreateMaterialConsumerDrain()),
      expression_(expression), slot_(visual_, admission_, services_.models->Models(),
                                     services_.objects->CreateRoots(), {Before, Failure, this}) {}
void AppearanceModel::Prepare(ModelAssetServices services, const api::SceneObjects &scene,
                              const api::VisualObjects &visuals, const api::AdventureConfig &config,
                              const Appearance &source, VisualRoot root, const ModelAssetInput *payload,
                              const api::LocalAssetBundle::Factory& bundles) {
    if (status_.started || status_.closing)
        throw std::logic_error("appearance model is single-use");
    status_.started = true;
    status_.has_payload = payload != nullptr;
    // Input/config failures are independent of geometry. Receipts remain in
    // Inputs(), not a single readiness gate that hides other capabilities.
    inputs_.Prepare(services.objects, config, source);
    if (!visual_.Prepare(services.objects, scene, services.arrays, visuals, source.template_prefab, root,
                         payload ? payload->local_art_bundle : std::string{}, bundles).complete)
        return;
    if (payload) {
        if (!payload->segment_contact.error.empty())
            ReportSegmentContact(payload->segment_contact.error.c_str());
        if (payload->secondary_motion) {
            try {
                secondary_motion_ = services_.models->CreateSecondaryMotion();
                if (!secondary_motion_)
                    throw std::runtime_error("inactive Art secondary motion provider unavailable");
                status_.secondary_motion = secondary_motion_->Prepare(visual_.Status().art, *payload->secondary_motion);
                if (!status_.secondary_motion.prepared) {
                    status_.errors.insert(status_.errors.end(), status_.secondary_motion.errors.begin(),
                                          status_.secondary_motion.errors.end());
                    return;
                }
            } catch (const std::exception& error) {
                status_.errors.push_back(error.what());
                return;
            }
            if (payload->segment_contact.input)
                try {
                    status_.segment_contact.emplace();
                    auto contact = api::PrepareSegmentContact(*payload->segment_contact.input, *payload->secondary_motion);
                    segment_targets_ = std::move(contact.targets);
                    segment_update_ = std::move(contact.update);
                } catch (const std::exception& error) {
                    ReportSegmentContact(error.what());
                }
        }
        status_.discovery = targets_.Discover(services.objects, scene, services.arrays, renderers_, *payload,
                                              visual_.Status().art, visual_.Status().source, &visuals);
        if (!status_.discovery.result.complete)
            return;
        status_.resources =
            assets_.Prepare(services, *payload, status_.discovery.art_transform, status_.discovery.targets);
        if (!status_.resources.result.complete)
            return;
        status_.publication = assets_.Apply(); // all roles before official admission
        if (!status_.publication.complete)
            return;
        for (const auto& mesh : payload->manifest.meshes)
            if (!mesh.visibility_label.empty())
                parts_.push_back({mesh.renderer, mesh.visibility_label});
        if (!parts_.empty())
            part_objects_ = visuals;
    }
    if (expression_)
        expression_->PrepareArt(visual_.Status().art);
    status_.prepared = true;
}
void AppearanceModel::PrepareLookSupport(api::LookSupportServices services, const std::string& npc_prefab_path,
                                         const api::LookSupport::Factory& factory) {
    if (!status_.prepared || status_.closing || visual_.Status().supply_attempted)
        throw std::logic_error("LookAt inputs must be prepared on inactive private Art before submission");
    if (!look_) {
        try {
            look_ = factory ? factory() : nullptr;
        } catch (const std::exception& error) {
            status_.errors.push_back(std::string("LookAt: ") + error.what());
            return;
        }
    }
    if (!look_) {
        status_.errors.push_back("LookAt: support provider unavailable");
        return;
    }
    look_->Prepare(services, visual_.Status().art, npc_prefab_path);
    for (const auto& error : look_->Status().errors)
        status_.errors.push_back("LookAt: " + error);
}
const api::LookSupportStatus& AppearanceModel::Look() const {
    static const api::LookSupportStatus unused;
    return look_ ? look_->Status() : unused;
}
void AppearanceModel::Submit(api::ManagedObjects& objects, api::CharacterModelComponent* model) {
    if (!status_.prepared || status_.closing)
        throw std::logic_error("appearance not prepared for submission");
    if (look_ && !look_->SettleFailure())
        return;
    if (!ArmConsumers(model))
        return;
    slot_.Submit(objects, model);
    if (slot_.Status().adopted && slot_.Status().supply.returned)
        status_.weapons = inputs_.ApplyWeaponDefaults(admission_, model);
}
bool AppearanceModel::ArmConsumers(api::CharacterModelComponent* model) {
    if (status_.has_payload && !consumer_arm_attempted_) {
        consumer_arm_attempted_ = true;
        const auto consumer_input = assets_.ConsumerInput(visual_.Status().art);
        if (consumer_input.owned_materials.empty() && consumer_input.owned_texture_uses.empty()) {
            material_consumers_.reset();
            status_.material_consumers.phase = api::MaterialDrainPhase::Clear;
            return true;
        }
        try {
            if (material_consumers_)
                status_.material_consumers = material_consumers_->Arm(model, consumer_input);
            else {
                status_.material_consumers.phase = api::MaterialDrainPhase::Unknown;
                status_.material_consumers.errors = {"material consumer observer provider unavailable"};
            }
        } catch (const std::exception &error) {
            status_.material_consumers.phase = api::MaterialDrainPhase::Unknown;
            status_.material_consumers.errors = {error.what()};
        } catch (...) {
            status_.material_consumers.phase = api::MaterialDrainPhase::Unknown;
            status_.material_consumers.errors = {"material consumer observer arm failed"};
        }
        if (status_.material_consumers.phase != api::MaterialDrainPhase::Watching) {
            status_.prepared = false;
            for (const auto &error : status_.material_consumers.errors)
                status_.errors.push_back(error);
            return false;
        }
    }
    return true;
}
void AppearanceModel::BeginDirect(api::CharacterModelComponent* model) {
    if (!status_.prepared || status_.closing)
        throw std::logic_error("direct appearance is not prepared");
    if (!ArmConsumers(model))
        throw std::runtime_error(status_.errors.empty() ? "material consumer setup failed" : status_.errors.front());
    direct_ = true;
    slot_.BeginDirect(model);
}
void AppearanceModel::FinishDirect(bool attached) {
    slot_.FinishDirect(attached);
    if (attached && !slot_.Status().adopted)
        throw std::runtime_error("direct actor did not adopt its prepared Art");
    if (attached && secondary_motion_)
        try {
            // Exploration carriers bind secondary motion to the coupled controller pipeline, while external
            // secondary-motion bones lack baked tracks on the shared archetype controller and need
            // always-enabled simulation weight alongside hair look-at detachment and authored rest-pose injection.
            secondary_motion_->ConfigureSimulation({api::SecondaryMotionMode::Coupled, true, true, true});
        } catch (const std::exception& error) {
            status_.errors.push_back(error.what());
        }
    if (attached && secondary_motion_ && segment_update_)
        try {
            auto apply = [this, update = std::move(segment_update_)](const auto& poses, auto& writes) {
                update(poses, writes);
                ++status_.segment_contact->frames;
                if (!writes.empty())
                    ++status_.segment_contact->contact_frames;
            };
            secondary_motion_->BindPostUpdate(segment_targets_, std::move(apply),
                                               [this](const char* error) { ReportSegmentContact(error); });
            status_.segment_contact->bound = true;
        } catch (const std::exception& error) {
            ReportSegmentContact(error.what());
        }
}
void AppearanceModel::ReportSegmentContact(const char* error) {
    if (!status_.segment_contact)
        status_.segment_contact.emplace();
    status_.segment_contact->error = error;
    const auto message = std::string("segment contact: ") + error;
    if (std::find(status_.errors.begin(), status_.errors.end(), message) == status_.errors.end())
        status_.errors.push_back(message);
}
void AppearanceModel::StopSegmentContact() noexcept {
    if (secondary_motion_)
        secondary_motion_->ClearPostUpdate();
    if (status_.segment_contact)
        status_.segment_contact->bound = false;
}
void AppearanceModel::ResetSecondaryMotionAfterPlacement() {
    if (!direct_ || !status_.prepared || status_.closing || !slot_.Status().adopted)
        return;
    if (secondary_motion_)
        secondary_motion_->ResetAfterPlacement();
}
void AppearanceModel::SetPartVisible(std::string_view renderer, bool visible) {
    const auto part = std::find_if(parts_.begin(), parts_.end(), [&](const auto& entry) {
        return entry.renderer == renderer;
    });
    if (part == parts_.end())
        throw std::invalid_argument("model part is not declared");
    if (!direct_ || !status_.prepared || status_.payload_sealed || status_.closing || !slot_.Status().adopted)
        throw std::runtime_error("model part is not on the active private Art");
    if (part->visible == visible)
        return;
    const auto target = std::find_if(status_.discovery.targets.begin(), status_.discovery.targets.end(),
                                     [&](const auto& entry) { return entry.role == renderer; });
    if (target == status_.discovery.targets.end())
        throw std::runtime_error("model part renderer is unavailable");
    const auto object = part_objects_->GameObject(target->renderer);
    if (!object.call.returned || !object.object ||
        !part_objects_->SetActive(object.object, visible).returned)
        throw std::runtime_error("model part visibility could not be applied");
    part->visible = visible;
}
void AppearanceModel::Before(const api::ModelReleaseEvent &event, void *context) {
    auto &self = *static_cast<AppearanceModel *>(context);
    self.StopSegmentContact();
    self.status_.prepared = false;
    self.status_.payload_sealed = true;
    if (self.expression_) {
        try {
            self.expression_->SealBeforeRelease(event.binding);
        } catch (const std::exception &e) {
            self.status_.errors.push_back(std::string("expression seal: ") + e.what());
        } catch (...) {
            self.status_.errors.push_back("expression seal failed");
        }
    }
    if (self.status_.has_payload) {
        // An observation failure must not suppress independent renderer restore
        // or the original official unload. No second release sink is registered.
        try {
            if (!self.material_consumers_)
                throw std::runtime_error("material observer unavailable at release");
            self.status_.material_consumers = self.material_consumers_->CaptureBeforeRelease();
        } catch (const std::exception &e) {
            self.status_.material_consumers.phase = api::MaterialDrainPhase::Unknown;
            self.status_.material_consumers.errors.push_back(e.what());
        } catch (...) {
            self.status_.material_consumers.phase = api::MaterialDrainPhase::Unknown;
            self.status_.material_consumers.errors.push_back("material consumer capture failed");
        }
        self.status_.restoration = self.assets_.BeforeModelRelease();
    } else
        self.status_.restoration.complete = true;
    self.status_.payload_detached = self.status_.restoration.complete;
}
void AppearanceModel::Seal() noexcept {
    StopSegmentContact();
    status_.prepared = false;
    status_.payload_sealed = true;
    if (status_.has_payload)
        assets_.SealWithoutRestore();
}
void AppearanceModel::Failure(const api::ModelReleaseEvent &event, const char *error,
                              void *context) noexcept {
    auto &self = *static_cast<AppearanceModel *>(context);
    self.Seal();
    try {
        if (self.expression_)
            self.expression_->SealBeforeRelease(event.binding);
    } catch (...) {
    }
    try {
        self.status_.errors.push_back(error);
    } catch (...) {
    }
}
void AppearanceModel::OwnerGone() {
    StopSegmentContact();
    status_.prepared = false;
    status_.closing = true;
    if (expression_)
        expression_->SealBeforeRelease(slot_.Status().binding);
    slot_.OwnerGone();
    if (material_consumers_)
        material_consumers_->OwnerEnded();
}
void AppearanceModel::Superseded() {
    StopSegmentContact();
    status_.prepared = false;
    status_.closing = true;
    if (expression_)
        expression_->SealBeforeRelease(slot_.Status().binding);
    slot_.Superseded();
    if (material_consumers_)
        material_consumers_->OwnerEnded();
}
BindingResult AppearanceModel::Close(const api::VisualObjects& visuals) {
    if (status_.closed)
        return status_.cleanup;
    status_.closing = true;
    status_.prepared = false;
    StopSegmentContact();
    slot_.RequestUnload(); // owning Art callback restores BEFORE official unload
    if (!status_.payload_detached) {
        if (!status_.has_payload)
            status_.payload_detached = true;
        else if (!visual_.Status().supply_attempted && !status_.payload_sealed) {
            status_.restoration = assets_.Detach();
            status_.payload_detached = status_.restoration.complete;
            if (!status_.payload_detached)
                Seal(); // private hierarchy can retire; never retry stale writes
        } else if (!status_.payload_sealed)
            Seal(); // missing/uncertain release, no late restoration
    }
    BindingResult out;
    if (secondary_motion_) {
        status_.secondary_motion = secondary_motion_->Close();
        if (!status_.secondary_motion.closed)
            out.errors.push_back("secondary motion construction cleanup pending");
    }
    // Retire visual hierarchy even if a payload restore failed; payload native
    // resources are NOT destroyed until every consuming renderer is detached/dead.
    // Retire the hierarchy, but retain the independent template lease while
    // private materials (including caches' secondary clones) still use it.
    auto visual = visual_.Close(visuals, !status_.has_payload && status_.payload_detached);
    if (!status_.payload_detached && status_.payload_sealed) {
        const auto ended = assets_.ObserveReleasedRenderers();
        status_.payload_detached = ended.complete;
        out.errors.insert(out.errors.end(), ended.errors.begin(), ended.errors.end());
    }
    bool consumers_clear = !status_.has_payload;
    if (status_.has_payload) {
        if (!visual_.Status().supply_attempted) {
            if (material_consumers_)
                status_.material_consumers = material_consumers_->CloseUnsubmitted();
            consumers_clear = true; // never offered inactive private Art to official consumers
        } else if (material_consumers_) {
            status_.material_consumers = material_consumers_->Observe();
            consumers_clear = status_.material_consumers.phase == api::MaterialDrainPhase::Clear ||
                              status_.material_consumers.phase == api::MaterialDrainPhase::Closed;
        } else {
            consumers_clear = status_.material_consumers.phase == api::MaterialDrainPhase::Clear ||
                              status_.material_consumers.phase == api::MaterialDrainPhase::Closed;
        }
        if (!consumers_clear)
            out.errors.push_back("private material consumers retained/unobserved: materials=" +
                                 std::to_string(status_.material_consumers.retained_materials) +
                                 " textures=" + std::to_string(status_.material_consumers.retained_textures));
        out.errors.insert(out.errors.end(), status_.material_consumers.errors.begin(),
                          status_.material_consumers.errors.end());
    }
    if (status_.payload_detached && consumers_clear) {
        const auto assets = assets_.Close();
        out.errors.insert(out.errors.end(), assets.errors.begin(), assets.errors.end());
        if (assets.complete && material_consumers_) {
            status_.material_consumers = material_consumers_->Close();
            out.errors.insert(out.errors.end(), status_.material_consumers.errors.begin(),
                              status_.material_consumers.errors.end());
        }
        if (assets.complete)
            visual = visual_.Close(visuals, true);
    }
    const auto targets = targets_.Close(), inputs = inputs_.Close(), slot = slot_.Close();
    if (look_) {
        const auto look = look_->Close();
        out.errors.insert(out.errors.end(), look.errors.begin(), look.errors.end());
    }
    out.errors.insert(out.errors.end(), targets.errors.begin(), targets.errors.end());
    out.errors.insert(out.errors.end(), inputs.errors.begin(), inputs.errors.end());
    out.errors.insert(out.errors.end(), slot.errors.begin(), slot.errors.end());
    out.errors.insert(out.errors.end(), visual.errors.begin(), visual.errors.end());
    out.complete = out.errors.empty();
    status_.closed = out.complete;
    status_.cleanup = out;
    return out;
}
std::optional<api::ExpressionProfileBinding> AppearanceModel::ExpressionBinding() const {
    const auto &slot = slot_.Status();
    if (!status_.prepared || status_.closing || slot.release_seen || !slot.adopted || !slot.supply.returned ||
        !slot.binding.model)
        return {};
    return api::ExpressionProfileBinding{slot.binding, visual_.Status().art, [this] {
                                             const auto &current = slot_.Status();
                                             if (!status_.prepared || status_.closing ||
                                                 current.release_seen || !current.adopted ||
                                                 !current.supply.returned)
                                                 return false;
                                             const auto art = services_.models->Models().Art(current.binding.model);
                                             return art.read.returned && art.value == visual_.Status().art;
                                         }, direct_};
}
} // namespace hksr::framework
