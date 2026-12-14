#include <hksr/framework/appearance/AppearanceModel.hpp>
#include <hksr/model/SegmentContact.hpp>
#include <hksr/model/ModelRelease.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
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
                              const api::LocalAssetBundle::Factory& bundles,
                              const api::ArtAssemblySession::Factory& art_assembly) {
    if (status_.started || status_.closing)
        throw std::logic_error("appearance model is single-use");
    status_.started = true;
    status_.has_payload = payload != nullptr;
    // Input/config failures are independent of geometry. Receipts remain in
    // Inputs(), not a single readiness gate that hides other capabilities.
    inputs_.Prepare(services.objects, config, source);
    const bool independent_art = payload && payload->independent_art.has_value();
    if (independent_art) {
        if (!visual_.PrepareIndependent(services.objects, scene, visuals, *payload->independent_art, art_assembly).complete)
            return;
    } else {
        if (!visual_.Prepare(services.objects, scene, services.arrays, visuals, source.template_prefab, root,
                             payload ? payload->local_art_bundle : std::string{}, bundles).complete)
            return;
    }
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
            if (!payload->segment_contact.inputs.empty())
                try {
                    status_.segment_contact.emplace();
                    segment_contacts_.reserve(payload->segment_contact.inputs.size());
                    for (const auto& input : payload->segment_contact.inputs)
                        segment_contacts_.push_back(api::PrepareSegmentContact(input, *payload->secondary_motion));
                } catch (const std::exception& error) {
                    segment_contacts_.clear();
                    ReportSegmentContact(error.what());
                }
        }
        if (independent_art) {
            status_.discovery.art_transform = visual_.Status().art_transform;
            status_.discovery.targets.clear();
            for (const auto& [role, renderer] : visual_.IndependentRenderers())
                status_.discovery.targets.push_back({role, renderer, nullptr, nullptr, nullptr});
            status_.discovery.result.complete = true;
        } else {
            status_.discovery = targets_.Discover(services.objects, scene, services.arrays, renderers_, *payload,
                                                  visual_.Status().art, visual_.Status().source, &visuals);
            if (!status_.discovery.result.complete)
                return;
        }
        status_.resources =
            assets_.Prepare(services, *payload, status_.discovery.art_transform, status_.discovery.targets, &scene, bundles);
        if (!status_.resources.result.complete)
            return;
        status_.publication = assets_.Apply(); // all roles before official admission
        if (!status_.publication.complete)
            return;
        const bool can_query_shapes = services.mesh_templates.CanQueryShapes() && renderers_.CanControlBlendShapes();
        auto resolve_shape_targets = [&](const std::string& shape_name) {
            std::vector<std::pair<void*, std::int32_t>> out;
            if (shape_name.empty() || !can_query_shapes)
                return out;
            auto temp_roots = services_.objects->CreateRoots();
            const auto managed = services.objects.NewStringUtf8(shape_name.c_str());
            if (!managed.call.returned || !managed.object)
                return out;
            const auto root_id = temp_roots->Keep(managed.object);
            for (const auto& binding : status_.resources.mesh_bindings) {
                if (!binding.renderer || !binding.mesh)
                    continue;
                const auto idx = services.mesh_templates.ShapeIndex(binding.mesh, managed.object);
                if (idx.read.returned && idx.value >= 0)
                    out.emplace_back(binding.renderer, idx.value);
            }
            temp_roots->Release(root_id);
            return out;
        };
        for (const auto& desc : payload->manifest.settings) {
            PackageSettingState state;
            state.id = desc.id;
            state.label = desc.label;
            state.group = desc.group;
            state.description = desc.description;
            state.kind = desc.kind;
            SettingBinding binding;
            if (desc.kind == PackageSettingKind::Toggle) {
                state.value = desc.default_toggle;
                state.default_value = desc.default_toggle;
                binding.toggle_renderers = desc.renderers;
                binding.toggle_off_renderers = desc.off_renderers;
                binding.toggle_shoes_type = desc.shoes_type;
                binding.toggle_off_shoes_type = desc.off_shoes_type;
                for (const auto& r : desc.renderers)
                    applied_renderer_visibility_.emplace(r, true);
                for (const auto& r : desc.off_renderers)
                    applied_renderer_visibility_.emplace(r, true);
            } else if (desc.kind == PackageSettingKind::Slider) {
                state.value = desc.default_slider;
                state.default_value = desc.default_slider;
                state.min_value = desc.min_value;
                state.max_value = desc.max_value;
                if (!desc.blendshape.positive.empty())
                    binding.positive_shapes = resolve_shape_targets(desc.blendshape.positive);
                if (!desc.blendshape.negative.empty())
                    binding.negative_shapes = resolve_shape_targets(desc.blendshape.negative);
            } else {
                state.value = desc.default_choice;
                state.default_value = desc.default_choice;
                state.options.reserve(desc.options.size());
                binding.choice_renderers.reserve(desc.options.size());
                binding.choice_shoes_types.reserve(desc.options.size());
                for (const auto& opt : desc.options) {
                    state.options.push_back({opt.id, opt.label});
                    binding.choice_renderers.push_back(opt.renderers);
                    binding.choice_shoes_types.push_back(opt.shoes_type);
                    for (const auto& r : opt.renderers)
                        applied_renderer_visibility_.emplace(r, true);
                }
            }
            settings_.push_back(std::move(state));
            setting_bindings_.push_back(std::move(binding));
            if (desc.kind == PackageSettingKind::Slider)
                ApplyBlendShapeAt(settings_.size() - 1);
        }
        if (!applied_renderer_visibility_.empty()) {
            part_objects_ = visuals;
            ApplyRendererVisibility(false);
        }
        if (payload->pose_drivers) {
            twist_drivers_ = payload->pose_drivers->twist_bones;
            follower_drivers_ = payload->pose_drivers->follower_bones;
            oscillator_drivers_ = payload->pose_drivers->damped_oscillators;
            for (const auto& driver : payload->pose_drivers->angle_blendshapes) {
                auto targets = resolve_shape_targets(driver.shape);
                if (!targets.empty())
                    angle_shape_drivers_.push_back({driver, std::move(targets)});
            }
        }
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
    const bool has_pose_drivers = !twist_drivers_.empty() || !follower_drivers_.empty() ||
                                  !angle_shape_drivers_.empty() || !oscillator_drivers_.empty();
    const bool has_post_drivers = !segment_contacts_.empty() || has_pose_drivers;
    if (attached && has_pose_drivers && !secondary_motion_) {
        status_.errors.push_back(
            "pose drivers require an active secondary-motion SpringManager post-update binding");
    }
    if (attached && secondary_motion_ && has_post_drivers)
        try {
            std::vector<api::SpringPoseTarget> merged_targets;
            std::map<std::string, std::size_t> target_index;
            auto register_target = [&](const std::string& path, bool need_matrix) -> std::size_t {
                auto it = target_index.find(path);
                if (it != target_index.end()) {
                    if (need_matrix)
                        merged_targets[it->second].matrix = true;
                    return it->second;
                }
                const std::size_t idx = merged_targets.size();
                merged_targets.push_back({path, need_matrix});
                target_index.emplace(path, idx);
                return idx;
            };
            struct BoundContact {
                api::SpringPostUpdate update;
                std::vector<std::size_t> map;
            };
            std::vector<BoundContact> bound_contacts;
            bound_contacts.reserve(segment_contacts_.size());
            segment_resets_.clear();
            segment_resets_.reserve(segment_contacts_.size());
            for (auto& contact : segment_contacts_) {
                BoundContact entry;
                entry.update = std::move(contact.update);
                entry.map.reserve(contact.targets.size());
                for (const auto& t : contact.targets)
                    entry.map.push_back(register_target(t.path, t.matrix));
                if (contact.reset)
                    segment_resets_.push_back(std::move(contact.reset));
                bound_contacts.push_back(std::move(entry));
            }
            segment_contacts_.clear();
            struct BoundTwist {
                TwistBoneDriver driver;
                std::size_t target_idx = 0, parent_idx = 0, source_idx = 0;
            };
            std::vector<BoundTwist> bound_twists;
            bound_twists.reserve(twist_drivers_.size());
            for (const auto& d : twist_drivers_) {
                bound_twists.push_back({d, register_target(d.target, false), register_target(d.parent, false),
                                        register_target(d.source, false)});
            }
            struct BoundFollower {
                FollowerBoneDriver driver;
                std::size_t target_idx = 0, parent_idx = 0, source_idx = 0;
            };
            std::vector<BoundFollower> bound_followers;
            bound_followers.reserve(follower_drivers_.size());
            for (const auto& d : follower_drivers_) {
                bound_followers.push_back({d, register_target(d.target, false), register_target(d.parent, false),
                                           register_target(d.source, false)});
            }
            struct BoundAngle {
                BoundAngleBlendShape entry;
                std::size_t parent_idx = 0, child_idx = 0;
            };
            std::vector<BoundAngle> bound_angles;
            bound_angles.reserve(angle_shape_drivers_.size());
            for (const auto& entry : angle_shape_drivers_) {
                bound_angles.push_back(
                    {entry, register_target(entry.driver.parent, false), register_target(entry.driver.child, false)});
            }
            struct BoundOscillator {
                DampedOscillatorDriver driver;
                std::size_t target_idx = 0, parent_idx = 0;
                std::size_t setting_idx = (std::numeric_limits<std::size_t>::max)();
                std::vector<std::size_t> modifier_setting_indices;
            };
            struct OscillatorRuntime {
                std::vector<BoundOscillator> entries;
                std::vector<DampedOscillatorState> states;
                std::vector<float> scratch_mod_values;
                bool has_time = false;
                std::chrono::steady_clock::time_point last_time{};
                void Reset() noexcept {
                    has_time = false;
                    for (auto& s : states)
                        s = {};
                }
            };
            auto find_setting_idx = [&](const std::string& id) -> std::size_t {
                if (id.empty())
                    return (std::numeric_limits<std::size_t>::max)();
                for (std::size_t si = 0; si < settings_.size(); ++si) {
                    if (settings_[si].id == id)
                        return si;
                }
                return (std::numeric_limits<std::size_t>::max)();
            };
            auto oscillators = std::make_shared<OscillatorRuntime>();
            oscillators->entries.reserve(oscillator_drivers_.size());
            oscillators->states.resize(oscillator_drivers_.size());
            for (const auto& d : oscillator_drivers_) {
                std::vector<std::size_t> mod_indices;
                mod_indices.reserve(d.modifiers.size());
                for (const auto& mod : d.modifiers)
                    mod_indices.push_back(find_setting_idx(mod.setting_id));
                oscillators->entries.push_back({d, register_target(d.target, false), register_target(d.parent, false),
                                                find_setting_idx(d.setting_id), std::move(mod_indices)});
            }
            if (!oscillators->entries.empty()) {
                segment_resets_.push_back([oscillators] { oscillators->Reset(); });
            }
            auto apply = [this, contacts = std::move(bound_contacts), twists = std::move(bound_twists),
                          followers = std::move(bound_followers), angles = std::move(bound_angles),
                          oscillators = std::move(oscillators)](
                             const std::vector<api::SpringPose>& poses,
                             std::vector<api::SpringRotationWrite>& writes) {
                if (!contacts.empty()) {
                    bool any_contact_write = false;
                    for (const auto& c : contacts) {
                        if (!c.update)
                            continue;
                        std::vector<api::SpringPose> seg_poses(c.map.size());
                        for (std::size_t i = 0; i < c.map.size(); ++i)
                            seg_poses[i] = poses[c.map[i]];
                        std::vector<api::SpringRotationWrite> seg_writes;
                        c.update(seg_poses, seg_writes);
                        if (!seg_writes.empty())
                            any_contact_write = true;
                        for (auto& w : seg_writes)
                            writes.push_back({c.map[w.target], w.local_rotation});
                    }
                    if (status_.segment_contact) {
                        ++status_.segment_contact->frames;
                        if (any_contact_write)
                            ++status_.segment_contact->contact_frames;
                    }
                }
                for (const auto& t : twists) {
                    const auto q = EvaluateTwistBone(t.driver, poses[t.parent_idx], poses[t.source_idx]);
                    writes.push_back({t.target_idx, q});
                }
                for (const auto& f : followers) {
                    const auto q = EvaluateFollowerBone(f.driver, poses[f.parent_idx], poses[f.source_idx]);
                    writes.push_back({f.target_idx, q});
                }
                if (!oscillators->entries.empty()) {
                    const auto now = std::chrono::steady_clock::now();
                    float dt = 0.f;
                    if (oscillators->has_time) {
                        dt = std::chrono::duration<float>(now - oscillators->last_time).count();
                    } else {
                        oscillators->has_time = true;
                    }
                    oscillators->last_time = now;
                    for (std::size_t i = 0; i < oscillators->entries.size(); ++i) {
                        const auto& o = oscillators->entries[i];
                        const float setting_val =
                            o.setting_idx < settings_.size() ? PackageSettingNumericValue(settings_[o.setting_idx]) : 0.f;
                        oscillators->scratch_mod_values.resize(o.modifier_setting_indices.size());
                        for (std::size_t mi = 0; mi < o.modifier_setting_indices.size(); ++mi) {
                            const auto idx = o.modifier_setting_indices[mi];
                            oscillators->scratch_mod_values[mi] =
                                idx < settings_.size() ? PackageSettingNumericValue(settings_[idx])
                                                       : o.driver.modifiers[mi].setting_pivot;
                        }
                        const auto q = EvaluateDampedOscillator(
                            o.driver, oscillators->states[i], poses[o.parent_idx], poses[o.target_idx], dt, setting_val,
                            oscillators->scratch_mod_values.empty() ? nullptr
                                                                    : oscillators->scratch_mod_values.data(),
                            oscillators->scratch_mod_values.size());
                        writes.push_back({o.target_idx, q});
                    }
                }
                if (!status_.payload_sealed && !status_.closing && renderers_.CanControlBlendShapes()) {
                    for (const auto& a : angles) {
                        const float w = EvaluateAngleBlendShape(a.entry.driver, poses[a.parent_idx], poses[a.child_idx]);
                        for (const auto& [renderer, shape_idx] : a.entry.targets)
                            (void)renderers_.SetBlendShapeWeight(renderer, shape_idx, w);
                    }
                }
            };
            secondary_motion_->BindPostUpdate(merged_targets, std::move(apply),
                                               [this](const char* error) { ReportSegmentContact(error); });
            if (status_.segment_contact)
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
    segment_resets_.clear();
    if (status_.segment_contact)
        status_.segment_contact->bound = false;
}
void AppearanceModel::ResetSecondaryMotionAfterPlacement() {
    if (!direct_ || !status_.prepared || status_.closing || !slot_.Status().adopted)
        return;
    for (const auto& reset : segment_resets_)
        if (reset)
            reset();
    if (secondary_motion_)
        secondary_motion_->ResetAfterPlacement();
}
void AppearanceModel::ApplyBlendShapeAt(std::size_t index) {
    if (index >= settings_.size() || index >= setting_bindings_.size())
        return;
    const auto& setting = settings_[index];
    if (setting.kind != PackageSettingKind::Slider)
        return;
    const auto& binding = setting_bindings_[index];
    if (binding.positive_shapes.empty() && binding.negative_shapes.empty())
        return;
    if (!renderers_.CanControlBlendShapes())
        return;
    const float value = std::get<float>(setting.value);
    const float pos_weight = value > 0.f ? value : 0.f;
    const float neg_weight = value < 0.f ? -value : 0.f;
    for (const auto& [renderer, shape_idx] : binding.positive_shapes)
        (void)renderers_.SetBlendShapeWeight(renderer, shape_idx, pos_weight);
    for (const auto& [renderer, shape_idx] : binding.negative_shapes)
        (void)renderers_.SetBlendShapeWeight(renderer, shape_idx, neg_weight);
}
void AppearanceModel::ApplyRendererVisibility(bool strict) {
    if (applied_renderer_visibility_.empty() || !part_objects_)
        return;
    std::map<std::string, bool> desired;
    for (const auto& [renderer, _] : applied_renderer_visibility_)
        desired.emplace(renderer, true);
    for (std::size_t i = 0; i < settings_.size(); ++i) {
        const auto& s = settings_[i];
        const auto& b = setting_bindings_[i];
        if (s.kind != PackageSettingKind::Choice)
            continue;
        const auto& active_opt = std::get<std::string>(s.value);
        std::size_t selected = s.options.size();
        for (std::size_t oi = 0; oi < s.options.size(); ++oi)
            if (s.options[oi].id == active_opt) {
                selected = oi;
                break;
            }
        for (std::size_t oi = 0; oi < b.choice_renderers.size(); ++oi) {
            if (oi == selected)
                continue;
            for (const auto& r : b.choice_renderers[oi]) {
                bool in_selected = false;
                if (selected < b.choice_renderers.size()) {
                    const auto& sel_list = b.choice_renderers[selected];
                    in_selected = std::find(sel_list.begin(), sel_list.end(), r) != sel_list.end();
                }
                if (!in_selected)
                    desired[r] = false;
            }
        }
    }
    for (std::size_t i = 0; i < settings_.size(); ++i) {
        const auto& s = settings_[i];
        const auto& b = setting_bindings_[i];
        if (s.kind != PackageSettingKind::Toggle)
            continue;
        const bool enabled = std::get<bool>(s.value);
        const auto& active_list = enabled ? b.toggle_renderers : b.toggle_off_renderers;
        const auto& inactive_list = enabled ? b.toggle_off_renderers : b.toggle_renderers;
        for (const auto& r : inactive_list) {
            const bool in_active = std::find(active_list.begin(), active_list.end(), r) != active_list.end();
            if (!in_active)
                desired[r] = false;
        }
    }
    for (const auto& [renderer, visible] : desired) {
        if (applied_renderer_visibility_[renderer] == visible)
            continue;
        const auto target = std::find_if(status_.discovery.targets.begin(), status_.discovery.targets.end(),
                                         [&](const auto& entry) { return entry.role == renderer; });
        if (target == status_.discovery.targets.end()) {
            if (strict)
                throw std::runtime_error("package setting renderer is unavailable: " + renderer);
            status_.errors.push_back("package setting renderer is unavailable: " + renderer);
            continue;
        }
        const auto object = part_objects_->GameObject(target->renderer);
        if (!object.call.returned || !object.object || !part_objects_->SetActive(object.object, visible).returned) {
            if (strict)
                throw std::runtime_error("package setting visibility could not be applied: " + renderer);
            status_.errors.push_back("package setting visibility could not be applied: " + renderer);
            continue;
        }
        applied_renderer_visibility_[renderer] = visible;
    }
}
std::optional<std::string> AppearanceModel::ActiveShoesType() const {
    std::optional<std::string> active;
    for (std::size_t i = 0; i < settings_.size() && i < setting_bindings_.size(); ++i) {
        const auto& s = settings_[i];
        const auto& b = setting_bindings_[i];
        if (s.kind == PackageSettingKind::Toggle) {
            const auto& shoe = std::get<bool>(s.value) ? b.toggle_shoes_type : b.toggle_off_shoes_type;
            if (!shoe.empty())
                active = shoe;
        } else if (s.kind == PackageSettingKind::Choice) {
            const auto& selected_id = std::get<std::string>(s.value);
            for (std::size_t oi = 0; oi < s.options.size() && oi < b.choice_shoes_types.size(); ++oi) {
                if (s.options[oi].id == selected_id) {
                    if (!b.choice_shoes_types[oi].empty())
                        active = b.choice_shoes_types[oi];
                    break;
                }
            }
        }
    }
    return active;
}
void AppearanceModel::SetPackageSetting(std::string_view id, const PackageSettingValue& value) {
    const auto it = std::find_if(settings_.begin(), settings_.end(), [&](const auto& s) { return s.id == id; });
    if (it == settings_.end())
        throw std::invalid_argument("package setting is not declared");
    if (!direct_ || !status_.prepared || status_.payload_sealed || status_.closing || !slot_.Status().adopted)
        throw std::runtime_error("package setting is not on the active private Art");
    const auto index = static_cast<std::size_t>(it - settings_.begin());
    if (it->kind == PackageSettingKind::Toggle) {
        const auto* v = std::get_if<bool>(&value);
        if (!v)
            throw std::invalid_argument("toggle package setting requires boolean value");
        if (std::get<bool>(it->value) == *v)
            return;
        const auto prev = it->value;
        it->value = *v;
        try {
            ApplyRendererVisibility(true);
        } catch (...) {
            it->value = prev;
            throw;
        }
    } else if (it->kind == PackageSettingKind::Slider) {
        const auto* v = std::get_if<float>(&value);
        if (!v || !std::isfinite(*v))
            throw std::invalid_argument("slider package setting requires finite number");
        it->value = std::clamp(*v, it->min_value, it->max_value);
        ApplyBlendShapeAt(index);
    } else {
        const auto* v = std::get_if<std::string>(&value);
        if (!v)
            throw std::invalid_argument("choice package setting requires string option id");
        const bool valid_option = std::any_of(it->options.begin(), it->options.end(),
                                              [&](const auto& opt) { return opt.id == *v; });
        if (!valid_option)
            throw std::invalid_argument("choice package setting option is not declared");
        if (std::get<std::string>(it->value) == *v)
            return;
        const auto prev = it->value;
        it->value = *v;
        try {
            ApplyRendererVisibility(true);
        } catch (...) {
            it->value = prev;
            throw;
        }
    }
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
