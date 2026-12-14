#include <hksr/framework/character/SceneCharacters.hpp>
#include <hksr/framework/character/ControlSubmission.hpp>
#include <hksr/framework/character/LocomotionActionFilter.hpp>
#include <hksr/framework/presentation/movement/VisualMovement.hpp>
#include <stdexcept>
#include <cmath>
#include <chrono>
#include <set>
#include <algorithm>

namespace hksr::framework {
void SceneCharacters::SetPackageSetting(std::uint64_t id, std::uint64_t creation, std::string_view setting_id,
                                        const PackageSettingValue& value, const api::WorldFrame& frame) {
    auto& entry = Edit(id);
    if (!Active(id, frame) || entry.active->creation != creation)
        throw std::runtime_error("package setting belongs to another character creation");
    entry.active->session->SetPackageSetting(setting_id, value);
    if (const auto* settings = entry.active->session->Character().PackageSettings()) {
        for (const auto& s : *settings) {
            if (s.id == setting_id) {
                if (SamePackageSettingValue(s.value, s.default_value))
                    entry.restore.package_settings.erase(s.id);
                else
                    entry.restore.package_settings[s.id] = s.value;
                break;
            }
        }
    }
}
void SceneCharacters::SelectExpression(std::uint64_t id, ExpressionSelection selection) {
    auto &entry = Edit(id);
    if (!entry.plan.expression_profile)
        throw std::runtime_error(entry.plan.expression_error.empty()
                                     ? "character has no loaded expression profile"
                                     : entry.plan.expression_error);
    if (!std::isfinite(selection.transition_seconds) || selection.transition_seconds < 0 ||
        (selection.pose && (selection.pose->empty() || selection.pose->find('\0') != std::string::npos)))
        throw std::invalid_argument("invalid expression pose/transition");
    if (entry.active) {
        std::string error;
        if (!entry.active->session->RequestExpression(selection, error))
            throw std::runtime_error(error);
    } else if (selection.pose) {
        const auto &choices = entry.plan.expression_profile->choices;
        if (std::none_of(choices.begin(), choices.end(),
                         [&](const auto &choice) { return choice.id == *selection.pose; }))
            throw std::runtime_error("expression choice is not prepared for this inactive instance");
    }
    entry.restore.expression_selection = std::move(selection); // process memory, independent of body action
}
namespace {
std::shared_ptr<const NpcActionLibrary> EffectiveNpcActionLibrary(
    const std::shared_ptr<const NpcActionLibrary>& global_library,
    const std::shared_ptr<const NpcActionPackage>& local_actions) {
    if (!local_actions)
        return global_library;
    auto merged = global_library ? std::make_shared<NpcActionLibrary>(*global_library)
                                 : std::make_shared<NpcActionLibrary>();
    merged->packages[local_actions->id] = local_actions;
    return merged;
}
} // namespace
std::uint64_t SceneCharacters::PublishNpcActionPackages(std::shared_ptr<const NpcActionLibrary> library) {
    if (closing_)
        throw std::logic_error("character registry is closing");
    auto next = library ? std::make_shared<NpcActionLibrary>(*library) : std::make_shared<NpcActionLibrary>();
    next->revision = npc_action_library_->revision + 1;
    npc_action_library_ = std::move(next);
    for (auto &[id, entry] : entries_) {
        (void)id;
        entry.plan.npc_action_library = EffectiveNpcActionLibrary(
            npc_action_library_, entry.plan.local_actions); // prospective choices only; active intents pin inputs
    }
    return npc_action_library_->revision;
}
void SceneCharacters::CheckNpcPackageSelection(const NpcPackageSelection &selection) const {
    CheckNpcPackageSelection(selection, *npc_action_library_);
}
void SceneCharacters::CheckNpcPackageSelection(const NpcPackageSelection &selection,
                                               const NpcActionLibrary &library) const {
    const auto package = library.packages.find(selection.package_id);
    if (package == library.packages.end())
        throw std::runtime_error("NPC action package is not installed: " + selection.package_id);
    if (!package->second->actions.count(selection.action_key))
        throw std::runtime_error("NPC package action is not defined: " + selection.action_key);
}
ActionRequest SceneCharacters::BindNpcMotion(ActionRequest request, const CharacterPlan& plan) const {
    if (auto *npc = std::get_if<NpcMotion>(&request); npc && npc->package) {
        npc->definition.reset();
        const auto& library = plan.npc_action_library ? *plan.npc_action_library : *npc_action_library_;
        const auto package = library.packages.find(npc->package->package_id);
        if (package != library.packages.end()) {
            npc->definition = package->second;
            const auto action = npc->definition->actions.find(npc->package->action_key);
            if (action != npc->definition->actions.end() && !action->second.character_package.empty() &&
                action->second.character_package != plan.package.id)
                throw std::runtime_error("NPC package action belongs to another character package");
        }
    }
    return request;
}
void SceneCharacters::InvalidateNpcMotionSource(std::uint64_t id) {
    auto &entry = entries_.at(id);
    if (entry.active)
        entry.active->session->InvalidateNpcMotionSource();
}
void SceneCharacters::InvalidateNpcMotionSources() {
    for (auto &[id, entry] : entries_) {
        (void)id;
        if (entry.active)
            entry.active->session->InvalidateNpcMotionSource();
    }
}
namespace {
ActorCapabilities ComputeCapabilities(const CharacterPlan& plan) {
    ActorCapabilities caps;
    const bool battle_only =
        plan.package.construction == ConstructionKind::BattleActor ||
        (plan.direct_visual && !plan.package.direct_visual);
    caps.has_exploration = !battle_only;
    caps.has_battle = bool(plan.alternate);
    caps.default_domain = battle_only ? ActionDomain::Battle : ActionDomain::Exploration;
    caps.supports_follow = caps.has_exploration;
    caps.supports_gaze = caps.has_exploration;
    caps.framework_auto_gaze = plan.package.UsesExplorationCarrier();
    caps.uses_independent_clips = plan.package.UsesIndependentClips();
    return caps;
}
void CanonicalNpcSelection(ActionRequest &request) {
    if (auto *npc = std::get_if<NpcMotion>(&request)) {
        npc->definition.reset();
        if (npc->package)
            npc->id = 0;
    }
}
void NormalizeRestorePhase(const CharacterPlan &plan, CharacterRestoreState &restore) {
    PresentationState phase;
    phase.Configure(plan.presentation_profile, restore.presentation_phase);
    restore.presentation_phase = phase.Phase();
}
} // namespace
void SceneCharacters::ConfigurePrograms(VisualProgramLibrary programs, VisualProgramProviders providers) {
    PublishTaskCatalogs(std::move(programs.catalogs));
    for (auto& [source, input] : programs.sources)
        if (input && !input->tasks)
            programs_.sources.emplace(source, std::move(input));
    program_providers_ = std::move(providers);
}
std::uint64_t SceneCharacters::PublishTaskCatalogs(TaskCatalogInputs catalogs) {
    if (closing_)
        throw std::logic_error("character registry is closing");
    const auto revision = task_catalog_revision_ + 1;
    TaskCatalogInputs published;
    for (const auto& [name, input] : catalogs) {
        if (!input || !input->tasks || name != input->tasks->id || input->program != input->tasks->visual)
            throw std::invalid_argument("invalid task catalog publication: " + name);
        auto copy = std::make_shared<VisualProgramInput>(*input);
        copy->catalog_revision = revision;
        published.emplace(name, std::move(copy));
    }
    auto defaults = SelectScriptDefaults(published);
    programs_.catalogs = std::move(published);
    programs_.sources = std::move(defaults);
    task_catalog_revision_ = revision;
    return revision;
}
void SceneCharacters::BindProfile(CharacterPlan &plan) const {
    plan.npc_action_library = EffectiveNpcActionLibrary(npc_action_library_, plan.local_actions);
    if (!plan.visual_program)
        for (const auto& root : plan.action_sources) {
            const auto found = programs_.sources.find(root.source.path);
            if (found != programs_.sources.end() &&
                (found->second->tasks
                     ? found->second->tasks->domain == root.domain
                     : root.domain == ActionDomain::Battle && root.source.kind == api::ActionConfigKind::Battle)) {
                plan.visual_program = found->second;
                break;
            }
        }
    if (profiles_)
        for (const auto& root : plan.action_sources)
            if (root.domain == ActionDomain::Battle && root.source.kind == api::ActionConfigKind::Battle) {
                const auto found = profiles_->sources.find(root.source.path);
                if (found != profiles_->sources.end()) {
                    plan.presentation_profile = found->second;
                    break;
                }
            }
}
VisualProgramBindings SceneCharacters::BindProgram(std::uint64_t id, const CharacterPlan& plan) const {
    VisualProgramBindings bindings;
    if (!plan.visual_program)
        return bindings;
    bindings.character = id;
    bindings.task_contexts = task_contexts_;
    bindings.participant_watcher = task_contexts_;
    bindings.providers = program_providers_;
    bindings.placement_intent = entries_.at(id).placement_intent;
    bindings.pending_placement = [this, id]() -> std::optional<api::PlacementSnapshot> {
        const auto found = entries_.find(id);
        if (found == entries_.end() || !found->second.active || !found->second.active->controls)
            return {};
        const auto& controls = *found->second.active->controls;
        if (!controls.Status().placement_pending)
            return {};
        const auto pose = controls.PlannedPlacement();
        return pose.ready ? std::optional<api::PlacementSnapshot>(pose) : std::nullopt;
    };
    bindings.resolve_hit_receiver = [this](api::EntityOrigin target) { return HitTarget(target); };
    bindings.resolve_movement_source = [this](api::EntityOrigin target) {
        for (const auto& [id, entry] : entries_) {
            const auto live = VisualTarget(id);
            if (live.token.entity != target.token.entity || live.token.generation != target.token.generation ||
                live.world != target.world)
                continue;
            for (const auto& root : entry.plan.action_sources)
                if (root.source.kind == api::ActionConfigKind::Battle)
                    return root.source.path;
            throw std::runtime_error("movement target has no battle character source");
        }
        throw std::runtime_error("movement target is not a registered actor");
    };
    const bool saved = plan.persistence == CharacterPersistence::Layout;
    bindings.resolve_character = [this, saved](std::uint64_t target) {
        const auto found = entries_.find(target);
        if (saved && found != entries_.end() && found->second.plan.persistence == CharacterPersistence::Session)
            throw std::invalid_argument("a saved visual context cannot retain a session-only target");
        return VisualTarget(target);
    };
    bindings.restore_target = [this, id](std::uint64_t target) {
        const auto found = entries_.find(target), owner = entries_.find(id);
        if (found == entries_.end() || owner == entries_.end() || found->second.status.deleting ||
            !found->second.status.enabled || found->second.status.scene != owner->second.status.scene)
            return VisualStepResult{VisualStepState::Failed, "saved target is unavailable: " + std::to_string(target)};
        const auto& entry = found->second;
        if (entry.failed_revision == entry.revision)
            return VisualStepResult{VisualStepState::Failed, "saved target creation failed: " + entry.creation_error};
        return VisualStepResult{VisualStepState::Done, {}};
    };
    return bindings;
}
void SceneCharacters::ConfigureTaskPreview(CharacterPlan& plan, const std::string& catalog) const {
    ConfigureTaskCatalog(plan, catalog);
    plan.persistence = CharacterPersistence::Session;
}
void SceneCharacters::ConfigureTaskCatalog(CharacterPlan& plan, const std::string& catalog) const {
    const auto found = programs_.catalogs.find(catalog);
    if (found == programs_.catalogs.end() || !found->second || !found->second->tasks)
        throw std::invalid_argument("task catalog not registered: " + catalog);
    const auto& input = found->second;
    bool matches = false;
    for (const auto& root : plan.action_sources)
        if (root.domain == input->tasks->domain && root.source.path == input->program->source)
            matches = true;
    if (!matches)
        throw std::invalid_argument("task catalog source/domain does not match the prepared character: " + catalog);
    plan.visual_program = input;
}
api::EntityOrigin SceneCharacters::VisualTarget(std::uint64_t id) const {
    const auto found = entries_.find(id);
    if (closing_ || found == entries_.end())
        return {};
    const auto& entry = found->second;
    if (!entry.status.enabled || entry.status.deleting || !entry.active || entry.active->revision != entry.revision)
        return {};
    const auto& creation = entry.active->session->Character().Creation();
    if (creation.removal_requested || creation.closed)
        return {};
    for (const auto& entity : creation.entities)
        if (entity.token.entity == creation.factory.entity && !entity.disposed &&
            !api::TrackedEntities().IsDisposed(entity.token) &&
            api::TrackedEntities().Current(entity.token.entity).generation == entity.token.generation)
            return {entity.token, entry.active->world};
    return {};
}
std::shared_ptr<HitInbox> SceneCharacters::HitTarget(api::EntityOrigin origin) const {
    if (!origin.token.entity || !origin.token.generation || !origin.world)
        throw std::invalid_argument("hit target is not owned");
    for (const auto& [id, entry] : entries_) {
        const auto current = VisualTarget(id);
        if (current.token.entity != origin.token.entity || current.token.generation != origin.token.generation ||
            current.world != origin.world)
            continue;
        const auto* handoff = entry.active->session->Handoff();
        return handoff ? handoff->IncomingHits() : std::shared_ptr<HitInbox>{};
    }
    throw std::invalid_argument("hit target is not a live registered framework actor");
}
SceneCharacters::SceneCharacters(CharacterSessionServices services) : services_(std::move(services)) {
    create_ = [this](CharacterSession& session, const api::WorldFrame& frame, const SceneCreation& placement) {
        const auto& package = session.Plan().package;
        if (package.construction == ConstructionKind::BattleActor) {
            if (!session.Plan().alternate)
                throw std::invalid_argument("battle actor model source absent");
            session.Create(api::BattleActorCreateInput{
                frame.world, frame.manager.value, api::BattleActorKind::Monster, package.monster_id,
                "hksr.character." + std::to_string(placement.id),
                session.Plan().alternate->model.model_path,
                session.Plan().alternate->model.character_config,
                false, placement.placement.position, placement.placement.rotation});
            return;
        }
        if (package.construction == ConstructionKind::StoryActor) {
            if (!package.appearance)
                throw std::invalid_argument("independent actor model source absent");
            session.Create(api::StoryCreateInput{
                frame.world, frame.manager.value, "hksr.character." + std::to_string(placement.id),
                package.appearance->template_prefab, package.appearance->character_config});
            return;
        }
        // Store the owner before construction can return a partial result.
        // Prepare itself returns that result with all known GC roots.
        creation_inputs_.push_back({placement.id, {}});
        auto& input = creation_inputs_.back().value;
        input = services_.character.prepare(session.Plan().package.npc_id,
                                            ("hksr.character." + std::to_string(placement.id)).c_str(),
                                            placement.placement.position, placement.placement.rotation);
        if (!input->Status().ready)
            throw std::runtime_error(input->Status().error.empty() ? "private NPC inputs not ready"
                                                                   : input->Status().error);
        session.Create({frame.world, frame.manager.value, input->Definition(), input->Row(), true});
        // api::EntityCreationSession retains its own roots before calling the factory. These
        // construction roots can now drain independently of actor lifetime.
    };
}
std::uint64_t SceneCharacters::Add(std::string scene, CharacterPlan plan, std::optional<PlacedAction> action,
                                   CharacterPlacement placement, CharacterRestoreState restore) {
    if (closing_ || scene.empty())
        throw std::invalid_argument("scene character needs a scene and an open registry");
    if (restore.playback_rate != 1 && restore.playback_rate != 2)
        throw std::invalid_argument("playback rate must be 1 or 2");
    BindProfile(plan);
    NormalizeRestorePhase(plan, restore);
    Entry entry;
    entry.plan = std::move(plan);
    entry.restore = std::move(restore);
    if (entry.plan.visual_program)
        entry.placement_intent = std::make_shared<ActorMovementController>();
    if (action) {
        CanonicalNpcSelection(action->request);
        // A layout can still contain an old movement action removed from an installed action package.
        if (const auto* npc = std::get_if<NpcMotion>(&action->request);
            npc && npc->package && IsLocomotionPrimitiveName(npc->package->action_key)) {
            const auto& library = entry.plan.npc_action_library ? *entry.plan.npc_action_library : *npc_action_library_;
            const auto package = library.packages.find(npc->package->package_id);
            if (package != library.packages.end() &&
                !package->second->actions.count(npc->package->action_key))
                action.reset();
        }
    }
    entry.action = std::move(action);
    if (entry.active && entry.active->interaction)
        entry.active->interaction->action = false;
    if (entry.restore.task_selection) {
        if (entry.action)
            throw std::invalid_argument("a character cannot restore an action and a task simultaneously");
        entry.intent_owner = Entry::IntentOwner::Task;
    }
    if (entry.action)
        entry.action_intent = ++entry.next_action;
    entry.placement = placement;
    entry.status.id = ++next_;
    entry.status.scene = std::move(scene);
    entry.status.capabilities = ComputeCapabilities(entry.plan);
    entries_.emplace(next_, std::move(entry));
    return next_;
}
void SceneCharacters::ReturnToDefaultState(std::uint64_t id) {
    auto& entry = Edit(id);
    const bool had_action = entry.action.has_value();
    const bool had_task = entry.intent_owner == Entry::IntentOwner::Task || entry.pending_task.has_value() ||
                          entry.restore.task_selection.has_value();
    entry.action.reset();
    entry.action_intent = ++entry.next_action;
    entry.intent_owner = Entry::IntentOwner::Action;
    entry.restore.task_selection.reset();
    entry.pending_task.reset();
    entry.pending_task_finish = false;
    ++entry.task_revision;
    entry.task_preparation_error.clear();
    entry.action_error.clear();
    entry.visual_restore_error.clear();
    if (entry.active && entry.active->revision == entry.revision) {
        if (entry.active->follow) {
            entry.active->follow->braking_for_action = false;
            entry.active->follow->brake_elapsed = 0.f;
        }
        const auto default_domain = entry.status.capabilities.default_domain;
        const auto* handoff = entry.active->session->Handoff();
        const bool wrong_domain = handoff && handoff->Status().ready_domain != default_domain;
        if (had_action || had_task || wrong_domain) {
            entry.active->session->SupersedeQueuedAction();
            entry.return_to_default_pending = true;
            SubmitAction(entry);
        } else {
            entry.return_to_default_pending = false;
        }
    } else {
        entry.return_to_default_pending = false;
    }
}
std::uint64_t SceneCharacters::Select(std::uint64_t id, PlacedAction action) {
    auto &entry = Edit(id);
    CanonicalNpcSelection(action.request);
    if (IsDefaultExplorationAction(action)) {
        ReturnToDefaultState(id);
        return entry.action_intent;
    }
    if (const auto *selected = std::get_if<ProgramAction>(&action.request)) {
        const auto input = entry.plan.visual_program;
        if (action.domain != ActionDomain::Battle || !input || !input->program ||
            input->program->id != selected->program || !input->program->actions.count(selected->action))
            throw std::invalid_argument("visual program action absent from this character");
    }
    entry.action = std::move(action);
    entry.action_intent = ++entry.next_action;
    entry.intent_owner = Entry::IntentOwner::Action;
    entry.restore.task_selection.reset();
    entry.pending_task.reset();
    entry.return_to_default_pending = false;
    ++entry.task_revision;
    entry.task_preparation_error.clear();
    entry.action_error.clear();
    entry.visual_restore_error.clear();
    SubmitAction(entry);
    return entry.action_intent;
}
TaskControlResult SceneCharacters::ControlTask(std::uint64_t id, std::uint64_t creation, TaskControlInput input,
                                               const api::WorldFrame& frame) {
    auto& entry = Edit(id);
    if (!frame.battle.read.returned || frame.battle.value)
        throw std::logic_error("task previews require an exploration world");
    if (!creation || entry.status.creations != creation || !Active(id, frame))
        throw std::logic_error("task command targets an inactive or replaced creation");
    if (input.operation == TaskControlOperation::Select) {
        if (!input.selection)
            throw std::invalid_argument("task selection missing");
        ValidateTaskSelection(*input.selection);
        if (entry.plan.persistence == CharacterPersistence::Layout)
            for (const auto& [name, target] : input.selection->visual.targets) {
                if (!target)
                    continue;
                const auto found = entries_.find(target);
                if (found == entries_.end() || found->second.status.deleting ||
                    found->second.status.scene != entry.status.scene ||
                    found->second.plan.persistence != CharacterPersistence::Layout)
                    throw std::invalid_argument("saved task target must belong to this map layout: " + name);
            }
        auto queried = entry.active->session->ControlTask({TaskControlOperation::Query, input.selection});
        if (queried.selection->query.availability != TaskAvailability::Available)
            return queried;
        const auto& definition = entry.plan.visual_program->tasks->Resolve(queried.selection->resolved).definition;
        if (definition.mode == TaskExecutionMode::Input)
            return entry.active->session->ControlTask(std::move(input));
        entry.pending_task = std::move(input.selection);
        entry.pending_task_finish = false;
        if (entry.plan.persistence == CharacterPersistence::Layout) {
            entry.restore.task_selection = entry.pending_task;
            entry.action.reset();
        }
        ++entry.task_revision;
        entry.task_preparation_error.clear();
        entry.intent_owner = Entry::IntentOwner::Task;
        entry.return_to_default_pending = false;
        entry.active->session->SupersedeQueuedAction();
        if (auto submitted = SubmitTask(entry, &frame))
            return *submitted;
        queried.preparing = entry.pending_task ? std::optional<TaskKey>(entry.pending_task->task) : std::nullopt;
        queried.preparation_error = entry.task_preparation_error;
        return queried;
    }
    if (input.operation == TaskControlOperation::Finish && entry.pending_task) {
        entry.pending_task_finish = true;
        input.operation = TaskControlOperation::Query;
    }
    if (input.operation == TaskControlOperation::Cancel) {
        entry.pending_task.reset();
        entry.restore.task_selection.reset();
        ++entry.task_revision;
        entry.task_preparation_error.clear();
    }
    auto result = entry.active->session->ControlTask(std::move(input));
    if (entry.pending_task)
        result.preparing = entry.pending_task->task;
    if (!entry.task_preparation_error.empty())
        result.preparation_error = entry.task_preparation_error;
    if (result.preparation_error.empty() && entry.intent_owner == Entry::IntentOwner::Task)
        result.preparation_error = entry.active->session->Status().dispatch_error;
    return result;
}
bool SceneCharacters::PrepareDomain(Entry& entry, ActionDomain domain) {
    if (!entry.active)
        return false;
    if (!entry.active->controls)
        return true;
    const auto* handoff = entry.active->session->Handoff();
    if ((handoff && handoff->Status().ready_domain != domain) ||
        entry.active->controls->Status().gaze_phase == api::GazePhase::Restoring) {
        const auto phase = entry.active->controls->Suspend();
        if (phase == api::ControlPhase::Waiting || phase == api::ControlPhase::Running)
            return false;
        if (phase != api::ControlPhase::Returned)
            throw std::runtime_error("look target restoration failed before model handoff");
    }
    return true;
}
std::optional<TaskControlResult> SceneCharacters::SubmitTask(Entry& entry, const api::WorldFrame* frame) {
    if (!entry.pending_task || !entry.active || closing_ || !entry.status.enabled ||
        entry.active->revision != entry.revision)
        return {};
    const auto serial = entry.task_revision, creation = entry.status.creations;
    const auto selection = *entry.pending_task;
    try {
        if (!EnsureMovementStoppedForAction(entry, frame))
            return {};
        if (!PrepareDomain(entry, entry.plan.visual_program->tasks->domain))
            return {};
        if (serial != entry.task_revision || creation != entry.status.creations || !entry.active || closing_ ||
            !entry.status.enabled || entry.active->revision != entry.revision)
            return {};
        auto result = entry.active->session->ControlTask({TaskControlOperation::Select, selection});
        if (serial == entry.task_revision) {
            entry.pending_task.reset();
            if (result.selection && result.selection->intent) {
                entry.active->action_intent = entry.action_intent;
                if (entry.pending_task_finish)
                    entry.active->session->ControlTask({TaskControlOperation::Finish, {}});
            } else if (result.selection) {
                entry.task_preparation_error = "task conditions changed while preparing";
                for (const auto& reason : result.selection->query.reasons)
                    entry.task_preparation_error += "; " + reason.source + ": " + reason.detail;
            }
        }
        return result;
    } catch (const std::exception& error) {
        if (serial == entry.task_revision) {
            entry.task_preparation_error = error.what();
            entry.pending_task.reset();
        }
        return {};
    }
}
void SceneCharacters::SubmitAction(Entry& entry, const api::WorldFrame* frame) {
    if (entry.intent_owner == Entry::IntentOwner::Task || !entry.active || closing_ ||
        !entry.status.enabled || entry.active->revision != entry.revision || !entry.action_error.empty())
        return;
    if (entry.return_to_default_pending) {
        const auto intent = entry.action_intent;
        const auto creation = entry.status.creations;
        const auto default_domain = entry.status.capabilities.default_domain;
        try {
            if (!PrepareDomain(entry, default_domain))
                return;
            if (entry.action_intent != intent || entry.status.creations != creation || !entry.active || closing_ ||
                !entry.status.enabled || entry.active->revision != entry.revision)
                return;
            entry.active->session_action = entry.active->session->Queue(
                default_domain,
                default_domain == ActionDomain::Battle ? ActionRequest{BattleIdle{}} : DefaultIdleAction(entry));
            entry.active->action_intent = entry.action_intent;
            entry.return_to_default_pending = false;
        } catch (const std::exception& error) {
            if (entry.action_intent == intent) {
                entry.action_error = error.what();
                entry.return_to_default_pending = false;
            }
        }
        return;
    }
    if (!entry.action || entry.active->action_intent == entry.action_intent)
        return;
    const auto intent = entry.action_intent;
    const auto creation = entry.status.creations;
    try {
        if (!EnsureMovementStoppedForAction(entry, frame))
            return;
        if (!PrepareDomain(entry, entry.action->domain))
            return;
        if (entry.action_intent != intent || entry.status.creations != creation || !entry.active || closing_ ||
            !entry.status.enabled || entry.active->revision != entry.revision)
            return;
        entry.active->session_action =
            entry.active->session->Queue(entry.action->domain, BindNpcMotion(entry.action->request, entry.plan));
        entry.active->action_intent = entry.action_intent;
    } catch (const std::exception& error) {
        if (entry.action_intent == intent)
            entry.action_error = error.what();
    }
}
std::shared_ptr<const ControlSubmission> SceneCharacters::Place(std::uint64_t id, CharacterPlacement pose,
                                                                bool relative) {
    auto& entry = Edit(id);
    if (!entry.active || !entry.active->controls || !entry.status.enabled || entry.active->revision != entry.revision)
        throw std::runtime_error("position controls require an active instance");
    auto submission = std::make_shared<ControlSubmission>();
    submission->Bind(entry.status.creations,
                     entry.active->controls->Place(pose.position, pose.rotation, relative, pose.snap_to_ground));
    if (entry.active->follow) {
        entry.active->follow->controller.Reset();
        if (entry.active->follow->navigation)
            entry.active->follow->navigation->Stop();
    }
    if (entry.placement_intent)
        entry.placement_intent->Reposition();
    if (pose.snap_to_ground)
        entry.placement.snap_to_ground = pose.snap_to_ground;
    return submission;
}
std::shared_ptr<const ControlSubmission> SceneCharacters::Look(std::uint64_t id, LookIntent intent) {
    if (closing_)
        throw std::logic_error("scene registry closing");
    if (!std::isfinite(intent.max_distance) || intent.max_distance < 0)
        throw std::invalid_argument("gaze distance must be finite and nonnegative");
    if (intent.mode == LookMode::Instance && intent.target == id)
        throw std::invalid_argument("cannot look at own head");
    if (intent.mode == LookMode::Point &&
        (!std::isfinite(intent.point.x) || !std::isfinite(intent.point.y) || !std::isfinite(intent.point.z)))
        throw std::invalid_argument("look point must be finite");
    auto& entry = Edit(id);
    if (intent.mode == LookMode::Instance && entry.plan.persistence == CharacterPersistence::Layout &&
        entries_.at(intent.target).plan.persistence == CharacterPersistence::Session)
        throw std::invalid_argument("a saved character cannot retain a session-only gaze target");
    auto submission = std::make_shared<ControlSubmission>();
    const bool in_session = entry.active && entry.active->controls && entry.active->revision == entry.revision;
    if (in_session)
        submission->Bind(entry.status.creations, entry.active->controls->Look(intent));
    if (entry.look_submission)
        entry.look_submission->Supersede(in_session);
    entry.look = intent;
    entry.look_submission = submission;
    if (!entry.status.enabled)
        submission->Complete(api::ControlPhase::Cancelled, "gaze intent saved for disabled instance");
    return submission;
}
void SceneCharacters::SetEnabled(std::uint64_t id, bool enabled) {
    auto& entry = Edit(id);
    if (closing_ && enabled)
        throw std::logic_error("scene registry closing");
    if (entry.status.enabled != enabled) {
        if (!enabled)
            SaveVisualState(entry);
        entry.status.enabled = enabled;
        ++entry.revision;
    }
    if (!enabled && entry.look_submission)
        entry.look_submission->Complete(api::ControlPhase::Cancelled, "instance disabled");
}
void SceneCharacters::Rebuild(std::uint64_t id) {
    if (closing_)
        throw std::logic_error("scene registry closing");
    auto& entry = Edit(id);
    SaveVisualState(entry);
    entry.status.enabled = true;
    ++entry.revision;
}
void SceneCharacters::SetPlaybackRate(std::uint64_t id, unsigned rate) {
    if (rate != 1 && rate != 2)
        throw std::invalid_argument("playback rate must be 1 or 2");
    auto& entry = Edit(id);
    if (entry.active && entry.active->revision == entry.revision)
        entry.active->session->SetPlaybackRate(rate);
    entry.restore.playback_rate = rate;
}
void SceneCharacters::ReplacePlan(std::uint64_t id, CharacterPlan plan, CharacterRestoreState restore) {
    if (closing_)
        throw std::logic_error("scene registry closing");
    auto& entry = Edit(id);
    plan.persistence = entry.plan.persistence;
    restore.playback_rate = entry.restore.playback_rate;
    entry.plan = std::move(plan);
    entry.action.reset();
    entry.action_intent = 0;
    entry.action_error.clear();
    entry.visual_restore_error.clear();
    ++entry.revision;
    entry.pending_task.reset();
    entry.return_to_default_pending = false;
    ++entry.task_revision;
    entry.task_preparation_error.clear();
    BindProfile(entry.plan);
    NormalizeRestorePhase(entry.plan, restore);
    entry.restore = std::move(restore);
    entry.intent_owner = entry.restore.task_selection ? Entry::IntentOwner::Task : Entry::IntentOwner::Action;
    entry.placement_intent = entry.plan.visual_program ? std::make_shared<ActorMovementController>() : nullptr;
    entry.status.capabilities = ComputeCapabilities(entry.plan);
    entry.status.error.clear();
}
SceneCharacters::Entry& SceneCharacters::Edit(std::uint64_t id) {
    auto& entry = entries_.at(id);
    if (entry.status.deleting)
        throw std::logic_error("instance is being deleted");
    return entry;
}
void SceneCharacters::Delete(std::uint64_t id) {
    auto& entry = entries_.at(id);
    if (entry.status.deleting)
        return;
    entry.status.deleting = true;
    entry.status.enabled = false;
    ++entry.revision;
    if (entry.look_submission)
        entry.look_submission->Complete(api::ControlPhase::Cancelled, "instance deleted");
    for (auto& item : entries_)
        if (!item.second.status.deleting && item.second.look.mode == LookMode::Instance &&
            item.second.look.target == id) {
            LookIntent disabled;
            disabled.mode = LookMode::Disabled;
            Look(item.first, disabled);
        }
    for (auto& item : entries_)
        if (!item.second.status.deleting && item.second.follow.mode == FollowMode::Instance &&
            item.second.follow.target == id) {
            auto updated = item.second.follow;
            updated.mode = FollowMode::Disabled;
            updated.target = 0;
            SetFollow(item.first, updated);
        }
}
void SceneCharacters::Shutdown() {
    closing_ = true;
    for (auto& item : entries_) {
        item.second.status.enabled = false;
        if (item.second.look_submission)
            item.second.look_submission->Complete(api::ControlPhase::Cancelled, "host shutdown");
    }
}
void SceneCharacters::Retire(Entry& entry) {
    if (!entry.active)
        return;
    if (!entry.status.deleting && entry.active->revision == entry.revision)
        SaveVisualState(entry);
    entry.pending_task.reset();
    entry.return_to_default_pending = false;
    ++entry.task_revision;
    entry.intent_owner = entry.restore.task_selection ? Entry::IntentOwner::Task : Entry::IntentOwner::Action;
    if (entry.active->controls) {
        // Preserve returned gaze receipts, but keep an unapplied saved target
        // waiting across automatic map retirement rather than cancelling it.
        if (entry.look_submission)
            entry.look_submission->AwaitCreation();
        api::PlacementSnapshot saved;
        saved.ready = true;
        saved.position = entry.placement.position;
        saved.rotation = entry.placement.rotation;
        const auto pose = entry.active->controls->PlannedPlacement(saved);
        if (pose.ready) {
            entry.placement.position = pose.position;
            entry.placement.rotation = pose.rotation;
        }
        entry.active->controls->Cancel();
    }
    if (entry.active->follow) {
        entry.active->follow->controller.Reset();
        if (entry.active->follow->navigation)
            entry.active->follow->navigation->Stop();
    }
    entry.active->session->Remove();
    entry.retired.push_back(std::move(*entry.active));
    entry.active.reset();
}
bool SceneCharacters::LiveEntities(const Epoch& epoch) {
    const auto& state = epoch.session->Character().Creation();
    if (state.creation.incomplete)
        return true; // unknown footprint is an actual ownership uncertainty
    for (const auto& entity : state.entities)
        if (!entity.disposed && !api::TrackedEntities().IsDisposed(entity.token))
            return true;
    return false;
}
void SceneCharacters::Service(const api::WorldFrame& frame, const std::optional<SceneAddress>& scene,
                              AppearanceServices appearance, api::AnimationInputTypes types) {
    if (servicing_)
        return;
    servicing_ = true;
    struct Exit {
        bool& flag;
        ~Exit() {
            flag = false;
        }
    } exit{servicing_};
    for (auto it = creation_inputs_.begin(); it != creation_inputs_.end();) {
        if (!it->value || it->value->Release())
            it = creation_inputs_.erase(it);
        else
            ++it;
    }
    const auto ids = Ids(); // synchronous callbacks can Add, but not extend this delivery's batch
    std::optional<api::PlacementSnapshot> interaction_player;
    std::optional<FormationFramePlan> formation_plan;
    std::vector<std::pair<std::uint64_t, api::Position3>> follower_positions;
    PrepareFollowFormationFrame(frame, scene, interaction_player, formation_plan, follower_positions);
    const bool address_available = scene && !scene->key.empty() && scene->incarnation;
    const bool can_create = !closing_ && address_available && frame.world && frame.manager.read.returned &&
                            frame.manager.value && frame.disposing.read.returned && !frame.disposing.value &&
                            frame.battle.read.returned && !frame.battle.value;
    bool started_creation = false;
    std::chrono::steady_clock::time_point creation_start;
    for (auto id : ids) {
        auto& entry = entries_.at(id);
        const auto* pending_handoff = entry.active ? entry.active->session->Handoff() : nullptr;
        const bool pending =
            !entry.active || entry.active->revision != entry.revision ||
            entry.active->action_intent != entry.action_intent ||
            entry.active->session->Status().selected_action != entry.active->session->Status().submitted_action ||
            !pending_handoff || pending_handoff->Status().phase != HandoffPhase::Ready;
        const api::OperationTrace::Sink disabled;
        auto advance = [&](Epoch& epoch) {
            api::OperationSpan span("character.advance");
            try {
                epoch.session->Service(frame, appearance, types);
            } catch (const std::exception& error) {
                entry.status.error = error.what();
            } catch (...) {
                entry.status.error = "unknown character service failure";
            }
        };
        const bool here = address_available && scene->key == entry.status.scene;
        // A missing scene observation is not proof of leaving a scene. It
        // prevents new creation, but does not destroy already-owned instances.
        if (entry.active && (closing_ || !entry.status.enabled || entry.active->revision != entry.revision ||
                             (address_available && (!here || entry.active->incarnation != scene->incarnation ||
                                                    entry.active->world != frame.world))))
            Retire(entry);
        for (auto it = entry.retired.begin(); it != entry.retired.end();) {
            api::OperationTrace timing("character.retire", id, it->creation, frame.sequence,
                                       it->session->Plan().package.id.c_str(), timing_enabled_ ? timing_ : disabled);
            const bool controls_closed = !it->controls || it->controls->Close(frame);
            const bool follow_closed = !it->follow || !it->follow->navigation || it->follow->navigation->Close(frame);
            const bool interaction_closed = ServiceInteractionSounds(it->interaction.get(), false);
            advance(*it);
            if (it->session->Status().closed && controls_closed && follow_closed && interaction_closed)
                it = entry.retired.erase(it);
            else
                ++it;
        }
        if (entry.active) {
            api::OperationTrace timing("character.advance", id, entry.active->creation, frame.sequence,
                                       entry.plan.package.id.c_str(), timing_enabled_ && pending ? timing_ : disabled);
            if (!frame.battle.read.returned || frame.battle.value) {
                if (entry.pending_task)
                    entry.task_preparation_error = "task preparation cancelled by world change";
                entry.pending_task.reset();
                ++entry.task_revision;
            } else
                SubmitTask(entry, &frame);
            SubmitAction(entry, &frame);
            advance(*entry.active);
            if (entry.active->revision == entry.revision)
                entry.restore.playback_rate = entry.active->session->PlaybackRate();
            if (const auto* handoff = entry.active->session->Handoff()) {
                if (entry.active->revision == entry.revision)
                    entry.restore.presentation_phase = handoff->Playback().presentation_phase;
            }
            // The session correlates native output. This layer only admits a
            // value belonging to the current logical intent and creation.
            if (entry.intent_owner == Entry::IntentOwner::Action && entry.active->revision == entry.revision &&
                entry.active->action_intent == entry.action_intent) {
                const auto action = entry.active->session->ActionStatus();
                if (action && action->request == entry.active->session_action && action->settled_successor) {
                    if (IsDefaultExplorationAction(*action->settled_successor))
                        entry.action.reset();
                    else
                        entry.action = action->settled_successor;
                }
            }
            if (entry.active->session->Status().closed)
                Retire(entry);
            else if (entry.active->controls) {
                const auto* handoff = entry.active->session->Handoff();
                const bool pending_action =
                    entry.pending_task || entry.return_to_default_pending ||
                    (entry.intent_owner == Entry::IntentOwner::Action && entry.action &&
                     entry.active->action_intent != entry.action_intent);
                const bool ready = handoff && handoff->Status().phase == HandoffPhase::Ready && !pending_action;
                ServiceInteraction(entry, frame, ready && here && frame.world == entry.active->world, interaction_player);
                if (entry.status.capabilities.framework_auto_gaze)
                    ServiceAutoGaze(entry, frame, ready && here && frame.world == entry.active->world, interaction_player);
                if (entry.status.capabilities.supports_follow)
                    ServiceFollow(entry, frame, ready && here && frame.world == entry.active->world, interaction_player,
                                  formation_plan, follower_positions);
                api::GameEntity* target = nullptr;
                if (entry.status.capabilities.supports_gaze) {
                    if (entry.look.mode == LookMode::Player && player_)
                        target = player_(frame);
                    else if (entry.look.mode == LookMode::Instance && entries_.count(entry.look.target)) {
                        if (const auto* other = Active(entry.look.target, frame))
                            target = other->Character().Creation().factory.entity;
                    }
                }
                const bool placing = entry.active->controls->Status().placement_pending;
                entry.active->controls->Service(frame, appearance, target, ready);
                const auto& live = entry.active->controls->Status();
                if (placing && !live.placement_pending && live.placement_phase == api::PlacementPhase::Applied) {
                    try {
                        entry.active->session->Character().ResetSecondaryMotionAfterPlacement();
                    } catch (const std::exception& error) {
                        entry.status.error = error.what();
                    }
                }
                if (ready && live.live.ready && !live.placement_pending &&
                    live.placement_phase != api::PlacementPhase::Failed) {
                    entry.placement.position = live.live.position;
                    entry.placement.rotation = live.live.rotation;
                }
            }
        }
        if (entry.active || !can_create || !entry.status.enabled || !here || closing_)
            continue;
        bool predecessor_live = false;
        for (const auto& old : entry.retired)
            if (old.world == frame.world && old.incarnation == scene->incarnation && LiveEntities(old))
                predecessor_live = true;
        if (predecessor_live)
            continue; // GC/native cleanup alone does not prevent a replacement
        if (entry.attempted_world == frame.world && entry.attempted_incarnation == scene->incarnation &&
            entry.attempted_revision == entry.revision)
            continue;
        // Spread a restored batch across frames. Native factories cannot be
        // preempted; always admit the first pending creation to avoid starving
        // it behind already-active actors, then use elapsed time, not a count cap.
        if (started_creation && std::chrono::steady_clock::now() - creation_start >= std::chrono::milliseconds(2))
            continue;
        if (!started_creation) {
            creation_start = std::chrono::steady_clock::now();
            started_creation = true;
        }
        entry.attempted_world = frame.world;
        entry.attempted_incarnation = scene->incarnation;
        entry.attempted_revision = entry.revision;
        entry.status.error.clear();
        entry.action_error = entry.visual_restore_error;
        entry.failed_revision = 0;
        entry.creation_error.clear();
        ++entry.status.creations; // includes constructor failures before an epoch exists
        api::OperationTrace timing("character.create", id, entry.status.creations, frame.sequence,
                                   entry.plan.package.id.c_str(), timing_enabled_ ? timing_ : disabled);
        try {
            {
                api::OperationSpan span("character.construct");
                entry.active.emplace(Epoch{std::make_unique<CharacterSession>(frame.world, entry.plan, services_, entry.restore,
                                                                               BindProgram(id, entry.plan)),
                                           frame.world, scene->incarnation, entry.revision});
                entry.active->creation = entry.status.creations;
            }
            if (entry.action && entry.action_error.empty()) {
                entry.active->session_action =
                    entry.active->session->Queue(entry.action->domain,
                                                 BindNpcMotion(entry.action->request, entry.plan));
                entry.active->action_intent = entry.action_intent;
            }
            {
                api::OperationSpan span("character.factory");
                if (const auto& direct = entry.plan.direct_visual)
                    entry.active->session->Create(api::VisualActorCreateInput{
                        frame.world, frame.manager.value, nullptr, nullptr, direct->freestyle_character,
                        direct->freestyle_config, entry.placement.position, entry.placement.rotation, {}}, appearance);
                else
                    create_(*entry.active->session, frame, SceneCreation{id, entry.placement});
            }
            if (entry.active->session->Status().phase == SessionPhase::Failed) {
                entry.failed_revision = entry.attempted_revision;
                entry.creation_error = entry.active->session->Status().errors.empty()
                                           ? "NPC creation failed"
                                           : entry.active->session->Status().errors.front();
                if (entry.look_submission)
                    entry.look_submission->Complete(api::ControlPhase::Failed, entry.creation_error);
            }
            if (create_controls_) {
                api::OperationSpan span("controls.initialize");
                const auto& npc = entry.active->session->Character().Creation();
                for (const auto& entity : npc.entities)
                    if (entity.token.entity == npc.factory.entity && !entity.disposed) {
                        try {
                            entry.active->controls =
                                std::make_unique<CharacterControls>(create_controls_(entity.token, frame.world));
                            if (entry.placement.snap_to_ground ||
                                entry.plan.package.construction == ConstructionKind::StoryActor)
                                entry.active->controls->Place(entry.placement.position, entry.placement.rotation, false,
                                                              entry.placement.snap_to_ground);
                            if (entry.status.capabilities.supports_gaze) {
                                auto receipt = entry.active->controls->Look(entry.look);
                                if (entry.look_submission)
                                    entry.look_submission->Bind(entry.status.creations, std::move(receipt));
                            } else if (entry.look_submission) {
                                entry.look_submission->Complete(api::ControlPhase::Cancelled,
                                                                "gaze is unavailable for this actor");
                            }
                        } catch (const std::exception& e) {
                            entry.status.error = std::string("optional controls: ") + e.what();
                            if (entry.look_submission)
                                entry.look_submission->Complete(api::ControlPhase::Failed, entry.status.error);
                        }
                        break;
                    }
            }
            if (entry.active->session->Status().phase == SessionPhase::NotCreated)
                throw std::runtime_error("creation callback did not submit the private NPC input");
            // Callback may remove/rebuild/shutdown. Retain its newer intent;
            // don't run appearance/actions for a superseded creation.
            if (closing_ || !entry.status.enabled || entry.active->revision != entry.revision)
                Retire(entry);
            else {
                api::OperationSpan span("character.first-service");
                entry.active->session->Service(frame, appearance, types);
                if (entry.active->revision == entry.revision)
                    entry.restore.playback_rate = entry.active->session->PlaybackRate();
            }
        } catch (const std::exception& error) {
            entry.status.error = error.what();
            entry.creation_error = error.what();
            if (entry.look_submission)
                entry.look_submission->Complete(api::ControlPhase::Failed, error.what());
            entry.failed_revision = entry.attempted_revision;
            Retire(entry);
        } catch (...) {
            entry.status.error = "unknown character creation failure";
            entry.creation_error = entry.status.error;
            if (entry.look_submission)
                entry.look_submission->Complete(api::ControlPhase::Failed, entry.status.error);
            entry.failed_revision = entry.attempted_revision;
            Retire(entry);
        }
    }
    // Entries remain owned and serviced while engine/session cleanup is pending.
    // Erase only at the delivery boundary, never from a synchronous callback.
    for (auto it = entries_.begin(); it != entries_.end();) {
        bool inputs = false;
        for (const auto& input : creation_inputs_)
            if (input.character == it->first && input.value) {
                inputs = true;
                break;
            }
        if (it->second.status.deleting && !it->second.active && it->second.retired.empty() && !inputs)
            it = entries_.erase(it);
        else
            ++it;
    }
}
SceneCharacterStatus SceneCharacters::Status(std::uint64_t id) const {
    const auto& entry = entries_.at(id);
    auto out = entry.status;
    if (entry.active && entry.active->interaction)
        out.interaction = entry.active->interaction->view;
    if (entry.plan.expression_profile || entry.plan.package.expression_profile ||
        !entry.plan.expression_error.empty()) {
        out.expression.emplace();
        out.expression->native.phase = api::ExpressionProfilePhase::Waiting;
        if (entry.plan.expression_profile)
            out.expression->choices = entry.plan.expression_profile->choices;
        if (entry.restore.expression_selection) {
            out.expression->requested_default = !entry.restore.expression_selection->pose;
            if (entry.restore.expression_selection->pose)
                out.expression->requested_pose = *entry.restore.expression_selection->pose;
        }
        if (!entry.plan.expression_error.empty()) {
            out.expression->native.phase = api::ExpressionProfilePhase::Failed;
            out.expression->native.errors = {entry.plan.expression_error};
        }
        if (entry.active) {
            if (const auto *runtime = entry.active->session->Character().Expression())
                out.expression = runtime->Status();
        }
    }
    std::set<std::string> material_diagnostics;
    const auto drain = [&](const api::MaterialDrainResult &result, const std::string &label) {
        if (result.phase == api::MaterialDrainPhase::Retained)
            material_diagnostics.insert(label + ": private material consumers retained (materials=" +
                                        std::to_string(result.retained_materials) +
                                        ", textures=" + std::to_string(result.retained_textures) + ")");
        if (result.phase == api::MaterialDrainPhase::Unknown && result.errors.empty())
            material_diagnostics.insert(label + ": private material consumer scope unobserved");
        for (const auto &error : result.errors)
            material_diagnostics.insert(label + ": " + error);
    };
    const auto diagnostics = [&](const CharacterInstance &character) {
        if (const auto *appearance = character.AppearanceConsumer()) {
            if (const auto *active = appearance->Active()) {
                drain(active->Status().material_consumers, "appearance");
                for (const auto &error : active->Status().resources.result.errors)
                    material_diagnostics.insert("appearance assets: " + error);
            }
            for (std::size_t i = 0; i < appearance->Status().retiring; ++i)
                if (const auto *old = appearance->Retiring(i))
                    drain(old->Status().material_consumers, "retiring appearance");
        }
        if (const auto *overlay = character.AlternatePayload()) {
            if (const auto *active = overlay->Active()) {
                drain(active->material_consumers, "overlay");
                for (const auto &error : active->preparation.result.errors)
                    material_diagnostics.insert("overlay assets: " + error);
            }
            for (std::size_t i = 0; i < overlay->Status().retiring; ++i)
                if (const auto *old = overlay->Retiring(i))
                    drain(old->material_consumers, "retiring overlay");
        }
    };
    if (entry.active)
        diagnostics(entry.active->session->Character());
    for (const auto &old : entry.retired)
        diagnostics(old.session->Character());
    for (const auto &error : material_diagnostics) {
        if (!out.error.empty())
            out.error += "; ";
        out.error += error;
    }
    out.npc_action_library = entry.plan.npc_action_library;
    out.local_actions_id = entry.plan.local_actions ? entry.plan.local_actions->id : std::string{};
    out.action_package_errors.clear();
    if (!entry.plan.local_actions_error.empty())
        out.action_package_errors.push_back("local actions (" + entry.plan.package.actions_file + "): " +
                                            entry.plan.local_actions_error);
    for (const auto &package : entry.plan.package.action_packages) {
        const auto library = out.npc_action_library;
        if (!library || !library->packages.count(package)) {
            const auto reason =
                library ? library->package_errors.find(package) : npc_action_library_->package_errors.end();
            out.action_package_errors.push_back(
                "NPC action package " + package + ": " +
                (library && reason != library->package_errors.end() ? reason->second : "not installed"));
        }
    }
    std::shared_ptr<CharacterTaskStatus> task_view;
    out.transient = entry.plan.persistence == CharacterPersistence::Session;
    out.active = entry.active.has_value();
    out.retiring = entry.retired.size();
    for (const auto& input : creation_inputs_)
        if (input.character == id && input.value)
            ++out.pending_inputs;
    out.revision = entry.revision;
    if (entry.failed_revision == entry.revision)
        out.creation_error = entry.creation_error;
    out.package = entry.plan.package;
    out.capabilities = ComputeCapabilities(entry.plan);
    out.placement = entry.placement;
    out.look = entry.look;
    if (entry.active && entry.active->follow) {
        out.follow = entry.active->follow->status;
        out.follow.intent = entry.follow;
        out.follow.effective_policy = entry.follow.EffectivePolicy(global_follow_policy_);
    } else {
        out.follow.intent = entry.follow;
        out.follow.effective_policy = entry.follow.EffectivePolicy(global_follow_policy_);
        out.follow.backend = FollowBackendKind::Exploration;
        out.follow.phase =
            entry.follow.mode == FollowMode::Disabled ? FollowPhase::Disabled : FollowPhase::Waiting;
        out.follow.gait = "idle";
    }
    out.playback_rate = entry.restore.playback_rate;
    out.skin_id = entry.plan.skin ? entry.plan.skin->Status().skin_id : 0;
    if (const auto input = entry.plan.visual_program; input && input->program) {
        out.visual_program = input->program->id;
        if (input->tasks) {
            out.task_catalog = input->tasks->id;
            out.task_catalog_revision = input->catalog_revision;
            task_view = std::make_shared<CharacterTaskStatus>();
            out.tasks = task_view;
            task_view->domain = input->tasks->domain;
            task_view->catalog = input->tasks;
            for (const auto& [name, task] : input->tasks->tasks)
                task_view->definitions.emplace(name, task.definition);
        }
        for (const auto& [key, action] : input->program->actions)
            out.program_actions.emplace(key, action.state);
    }
    if (entry.plan.alternate && entry.plan.alternate->initial_state.available)
        out.battle_idle_state = entry.plan.alternate->initial_state.value;
    PresentationState presentation;
    presentation.Configure(entry.plan.presentation_profile, entry.restore.presentation_phase);
    out.presentation_phase = presentation.Phase();
    out.battle_idle_state = presentation.Idle(out.battle_idle_state);
    if (entry.action && entry.intent_owner == Entry::IntentOwner::Action)
        out.action = ActionIntentStatus{
            entry.action_intent, 0, ActionIntentPhase::Waiting, {}, "waiting for this intent's active creation"};
    if (out.action && !entry.action_error.empty()) {
        out.action->phase = ActionIntentPhase::Failed;
        out.action->detail = entry.action_error;
    }
    if (entry.active) {
        out.active_revision = entry.active->revision;
        out.session = entry.active->session->Status();
        out.playback_rate = entry.active->session->PlaybackRate();
        out.playback_error = out.session->playback_error;
        const auto& character = entry.active->session->Character();
        if (const auto* segment = character.ContactStatus())
            out.segment_contact = *segment;
        const auto& npc = character.Creation();
        if (npc.create_returned && !npc.removal_requested && !npc.closed && out.active_revision == out.revision) {
            for (const auto& receipt : npc.entities)
                if (receipt.token.entity == npc.factory.entity && !receipt.disposed &&
                    !api::TrackedEntities().IsDisposed(receipt.token) && receipt.observation.loaded.read.returned &&
                    receipt.observation.loaded.value)
                    out.creation_ready = true;
            const auto* handoff = entry.active->session->Handoff();
            out.creation_ready = out.creation_ready && handoff && handoff->Status().phase == HandoffPhase::Ready &&
                                 handoff->Status().ready_domain.has_value();
            if (handoff && handoff->Status().ready_domain == ActionDomain::Battle) {
                if (const auto* overlay = character.AlternatePayload())
                    out.creation_ready = out.creation_ready && overlay->Active() && overlay->Active()->published;
            } else if (const auto* visual = character.AppearanceConsumer())
                out.creation_ready = out.creation_ready && visual->Active() && visual->Active()->Slot().adopted &&
                                     visual->Active()->Slot().supply.returned;
        }
        if (out.creation_ready) {
            if (const auto* settings = character.PackageSettings())
                out.package_settings = *settings;
        }
        if (const auto* outfit = entry.active->session->Character().Outfit())
            out.outfit = *outfit;
        for (const auto& error : entry.active->session->Character().Status().errors) {
            if (!out.error.empty())
                out.error += "; ";
            out.error += error;
        }
        if (const auto* handoff = entry.active->session->Handoff()) {
            out.visual_phase_override = handoff->HasPhaseVisualOverride();
            out.handoff = handoff->Status();
            out.playback = handoff->Playback();
            if (out.playback_error.empty())
                out.playback_error = out.playback->voice_error;
            if (task_view && handoff->HasTasks())
                task_view->control = handoff->QueryTasks();
            if (task_view) {
                if (entry.pending_task)
                    task_view->control.preparing = entry.pending_task->task;
                if (!entry.task_preparation_error.empty())
                    task_view->control.preparation_error = entry.task_preparation_error;
                if (task_view->control.preparation_error.empty() && entry.intent_owner == Entry::IntentOwner::Task)
                    task_view->control.preparation_error = entry.active->session->Status().dispatch_error;
            }
            // Use the same live phase owner as automatic completion. The plan
            // only supplies the fallback before a battle model becomes active.
            if (out.active_revision == out.revision && out.handoff->ready_domain == ActionDomain::Battle) {
                out.battle_idle_state = handoff->CurrentIdle();
                out.branch_state = handoff->BranchState();
            }
        }
        if (out.action && entry.active->action_intent != entry.action_intent && entry.action_error.empty()) {
            out.action->creation = out.creations;
            out.action->detail = "waiting for official gaze restoration before model handoff";
        }
        if (out.action && entry.active->revision == entry.revision &&
            entry.active->action_intent == entry.action_intent) {
            auto& action = *out.action;
            action.creation = out.creations;
            if (const auto execution = entry.active->session->ActionStatus();
                execution && execution->request == entry.active->session_action) {
                action.phase = execution->phase;
                action.outcome = execution->outcome;
                action.detail = execution->detail;
            }
        }
        if (entry.active->controls)
            out.controls = entry.active->controls->Status();
        if (const auto* appearance = entry.active->session->Character().AppearanceConsumer()) {
            if (const auto* visual = appearance->Active()) {
                const auto& look = visual->Look();
                out.look_support.kind = look.existing       ? LookSupportKind::Existing
                                        : look.prepared     ? LookSupportKind::Prepared
                                        : look.not_authored ? LookSupportKind::NotAuthored
                                                            : LookSupportKind::Pending;
                out.look_support.errors = look.errors;
                out.look_support.source = appearance->Status().look_source;
            }
        }
    }
    return out;
}
CharacterRestoreState SceneCharacters::CaptureRestoreState(std::uint64_t id) const {
    const auto& entry = entries_.at(id);
    auto result = entry.restore;
    if (entry.active && entry.active->revision == entry.revision) {
        result.playback_rate = entry.active->session->PlaybackRate();
        if (const auto* handoff = entry.active->session->Handoff())
            result.presentation_phase = handoff->Playback().presentation_phase;
    }
    result.visual_state = CaptureVisualProgram(id);
    result.task_selection = CaptureTask(id);
    result.manual_reaction = CaptureVisualReaction(id);
    return result;
}
std::optional<VisualProgramSnapshot> SceneCharacters::CaptureVisualProgram(std::uint64_t id) const {
    const auto& entry = entries_.at(id);
    if (entry.plan.persistence == CharacterPersistence::Session)
        return {};
    if (!entry.visual_restore_error.empty())
        throw std::runtime_error(entry.visual_restore_error);
    if (entry.active && entry.active->revision == entry.revision)
        if (const auto* handoff = entry.active->session->Handoff())
            return handoff->CaptureVisualProgram();
    return entry.restore.visual_state;
}
void SceneCharacters::SaveVisualState(Entry& entry) {
    if (entry.active && entry.active->revision == entry.revision) {
        entry.restore.playback_rate = entry.active->session->PlaybackRate();
        if (const auto* handoff = entry.active->session->Handoff())
            entry.restore.presentation_phase = handoff->Playback().presentation_phase;
    }
    // An unavailable reconstruction recipe must never prevent removal. Keep
    // the error explicit instead of replaying a continuation with empty state.
    try {
        entry.restore.task_selection = CaptureTask(entry.status.id);
        entry.restore.visual_state = CaptureVisualProgram(entry.status.id);
        entry.restore.manual_reaction = CaptureVisualReaction(entry.status.id);
        entry.visual_restore_error.clear();
    } catch (const std::exception& e) {
        entry.restore.visual_state.reset();
        entry.visual_restore_error = e.what();
    }
}
std::optional<TaskSelection> SceneCharacters::CaptureTask(std::uint64_t id) const {
    const auto& entry = entries_.at(id);
    if (entry.plan.persistence == CharacterPersistence::Session || entry.intent_owner != Entry::IntentOwner::Task)
        return {};
    if (entry.pending_task)
        return entry.pending_task;
    if (entry.active && !entry.active->session->Status().dispatch_error.empty())
        return entry.restore.task_selection;
    if (entry.active && entry.active->revision == entry.revision)
        if (const auto* handoff = entry.active->session->Handoff(); handoff && handoff->HasTasks())
            return handoff->CaptureTask();
    return entry.restore.task_selection;
}
void SceneCharacters::RestoreTask(std::uint64_t id, TaskSelection selection) {
    auto& entry = Edit(id);
    if (entry.active)
        throw std::logic_error("saved task must be installed before creation");
    ValidateTaskSelection(selection);
    if (!entry.plan.visual_program || !entry.plan.visual_program->tasks)
        throw std::invalid_argument("saved task catalog absent");
    entry.plan.visual_program->tasks->Resolve(selection.task);
    entry.restore.task_selection = std::move(selection);
    entry.action.reset();
    entry.intent_owner = Entry::IntentOwner::Task;
}
std::optional<TaskVisualReaction> SceneCharacters::CaptureVisualReaction(std::uint64_t id) const {
    const auto& entry = entries_.at(id);
    if (entry.plan.persistence == CharacterPersistence::Session)
        return {};
    if (entry.active && entry.active->revision == entry.revision)
        if (const auto* handoff = entry.active->session->Handoff())
            return handoff->ManualVisualReaction();
    return entry.restore.manual_reaction;
}
void SceneCharacters::RestoreVisualReaction(std::uint64_t id, TaskVisualReaction value) {
    auto& entry = Edit(id);
    if (entry.active)
        throw std::logic_error("saved reaction must be installed before character creation");
    if (value.source.empty() || value.source.find('\0') != std::string::npos)
        throw std::invalid_argument("invalid saved visual reaction source");
    entry.restore.manual_reaction = std::move(value);
}
void SceneCharacters::RestoreVisualProgram(std::uint64_t id, VisualProgramSnapshot value) {
    auto& entry = Edit(id);
    if (entry.active)
        throw std::logic_error("visual snapshot must be installed before character creation");
    CheckVisualRestore(entry.plan, value);
    entry.restore.visual_state = std::move(value);
    entry.visual_restore_error.clear();
}
void SceneCharacters::CheckVisualRestore(CharacterPlan plan, const VisualProgramSnapshot& value) const {
    BindProfile(plan);
    if (!plan.visual_program || !plan.visual_program->program)
        throw std::invalid_argument("saved visual program is not configured");
    ValidateVisualRestore(*plan.visual_program->program, value);
}
std::vector<std::uint64_t> SceneCharacters::Ids() const {
    std::vector<std::uint64_t> out;
    for (const auto& item : entries_)
        out.push_back(item.first);
    return out;
}
const CharacterSession* SceneCharacters::Active(std::uint64_t id, const api::WorldFrame& frame) const {
    if (!Contains(id))
        return nullptr;
    const auto& entry = entries_.at(id);
    if (closing_ || !entry.status.enabled || !entry.active || entry.active->revision != entry.revision ||
        entry.active->world != frame.world || !frame.disposing.read.returned || frame.disposing.value)
        return nullptr;
    return entry.active->session.get();
}
bool SceneCharacters::Closed() const {
    if (!closing_ || !creation_inputs_.empty())
        return false;
    for (const auto& item : entries_)
        if (item.second.active || !item.second.retired.empty())
            return false;
    return true;
}
} // namespace hksr::framework
