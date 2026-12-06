#include <hksr/framework/application/ApplicationCoordinator.hpp>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace hksr::framework {
namespace {
std::optional<OperationKind> OperationFor(const CharacterCommand& command) {
    return std::visit(
        [](const auto& value) -> std::optional<OperationKind> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, PrepareSource> || std::is_same_v<T, RetrySource>)
                return OperationKind::PrepareSource;
            else if constexpr (std::is_same_v<T, AddCharacter> || std::is_same_v<T, AddPreparedCharacter>)
                return OperationKind::Create;
            else if constexpr (std::is_same_v<T, ReplacePreparedCharacter>)
                return OperationKind::ReplaceSource;
            else if constexpr (std::is_same_v<T, RebuildCharacter>)
                return OperationKind::Rebuild;
            else if constexpr (std::is_same_v<T, DeleteCharacter>)
                return OperationKind::Delete;
            else if constexpr (std::is_same_v<T, EnableCharacter>)
                return value.enabled ? OperationKind::Enable : OperationKind::Disable;
            else if constexpr (std::is_same_v<T, SelectCharacterAction> || std::is_same_v<T, SelectCatalogAction> ||
                               std::is_same_v<T, IdleCharacter> || std::is_same_v<T, ReturnToDefaultState>)
                return OperationKind::Action;
            else if constexpr (std::is_same_v<T, PlaceCharacter>)
                return OperationKind::Placement;
            else if constexpr (std::is_same_v<T, LookCharacter>)
                return OperationKind::Gaze;
            else if constexpr (std::is_same_v<T, RequestCatalog> || std::is_same_v<T, ReleaseSource> ||
                               std::is_same_v<T, RefreshActionDocument> ||
                               std::is_same_v<T, RefreshAbilitySource> ||
                               std::is_same_v<T, ReadCharacterNpcActions> ||
                               std::is_same_v<T, BrowseCharacterActions> ||
                               std::is_same_v<T, ReadCharacterControllerActions> ||
                               std::is_same_v<T, ObserveCharacter> || std::is_same_v<T, LayoutCommand> ||
                               std::is_same_v<T, PublishNpcActionPackages> ||
                               std::is_same_v<T, ControlCharacterTask> ||
                               std::is_same_v<T, SetCameraPresentations> ||
                               std::is_same_v<T, PublishTaskCatalogs> ||
                               std::is_same_v<T, SetCharacterPlaybackRate> ||
                               std::is_same_v<T, SelectCharacterExpression> || std::is_same_v<T, LocalInteractionChoice> ||
                               std::is_same_v<T, SetCharacterModelPartVisible> ||
                               std::is_same_v<T, FollowCharacter> || std::is_same_v<T, SetGlobalFollowPolicy> ||
                               std::is_same_v<T, SetFollowFormations>)
                return {};
            else
                static_assert(std::is_same_v<T, void>, "operation history classification missing for character command");
        },
        command);
}
std::optional<std::string> EditedLayout(const CharacterCommand& command, const SceneCharacters& characters,
                                        const std::optional<SceneAddress>& scene) {
    return std::visit(
        [&](const auto& value) -> std::optional<std::string> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, AddCharacter>) {
                if (value.plan.persistence != CharacterPersistence::Layout)
                    return {};
                return value.scene.empty() ? (scene ? scene->key : std::string{}) : value.scene;
            } else if constexpr (std::is_same_v<T, AddPreparedCharacter>) {
                if (value.transient)
                    return {};
                return value.scene.empty() ? (scene ? scene->key : std::string{}) : value.scene;
            } else if constexpr (std::is_same_v<T, SelectCharacterAction> || std::is_same_v<T, SelectCatalogAction> ||
                                 std::is_same_v<T, EnableCharacter> || std::is_same_v<T, RebuildCharacter> ||
                                 std::is_same_v<T, DeleteCharacter> || std::is_same_v<T, IdleCharacter> ||
                                 std::is_same_v<T, ReturnToDefaultState> ||
                                 std::is_same_v<T, ReplacePreparedCharacter> || std::is_same_v<T, PlaceCharacter> ||
                                 std::is_same_v<T, LookCharacter> || std::is_same_v<T, FollowCharacter> ||
                                 std::is_same_v<T, ControlCharacterTask> ||
                                 std::is_same_v<T, SetCharacterPlaybackRate> ||
                                 std::is_same_v<T, SetCharacterModelPartVisible>) {
                if constexpr (std::is_same_v<T, ControlCharacterTask>)
                    if (value.input.operation == TaskControlOperation::Query)
                        return {};
                // Only persistent instances belong to the replacement. Session
                // previews survive it and must not inherit its edit restriction.
                if (characters.Plan(value.id).persistence != CharacterPersistence::Layout)
                    return {};
                return characters.Status(value.id).scene;
            } else if constexpr (std::is_same_v<T, RequestCatalog> || std::is_same_v<T, PrepareSource> ||
                                 std::is_same_v<T, RetrySource> || std::is_same_v<T, ReleaseSource> ||
                                 std::is_same_v<T, RefreshActionDocument> ||
                                 std::is_same_v<T, RefreshAbilitySource> ||
                                 std::is_same_v<T, ReadCharacterNpcActions> ||
                                 std::is_same_v<T, BrowseCharacterActions> ||
                                 std::is_same_v<T, ReadCharacterControllerActions> ||
                                 std::is_same_v<T, ObserveCharacter> ||
                                 std::is_same_v<T, SetCameraPresentations> ||
                                 std::is_same_v<T, PublishTaskCatalogs> || std::is_same_v<T, LayoutCommand> ||
                                 std::is_same_v<T, PublishNpcActionPackages> ||
                                 std::is_same_v<T, SelectCharacterExpression> ||
                                 std::is_same_v<T, LocalInteractionChoice> ||
                                 std::is_same_v<T, SetGlobalFollowPolicy> ||
                                 std::is_same_v<T, SetFollowFormations>)
                return {};
            else
                static_assert(std::is_same_v<T, void>, "layout effect classification missing for character command");
        },
        command);
}
}
ApplicationCoordinator::ApplicationCoordinator(ApplicationService& application, SceneCharacters& characters,
                                               std::unique_ptr<CatalogBrowser> catalog,
                                               ApplicationRuntimePorts runtime,
                                               std::function<void(const std::string&)> diagnostic)
    : application_(application), characters_(characters), catalog_(std::move(catalog)),
      runtime_(std::move(runtime)), diagnostic_(std::move(diagnostic)) {}
void ApplicationCoordinator::Trace(const std::string& value) const noexcept {
    if (diagnostic_)
        try {
            diagnostic_(value);
        } catch (...) {
        }
}
CatalogBrowser& ApplicationCoordinator::RequireCatalog() {
    if (!catalog_)
        throw std::runtime_error("official catalog reader unavailable");
    return *catalog_;
}
void ApplicationCoordinator::CloseCatalog() {
    if (catalog_ && catalog_->CancelPending())
        catalog_.reset();
}
void ApplicationCoordinator::ConfigureLayouts(std::shared_ptr<LayoutIo> io) {
    if (!catalog_) throw std::runtime_error("layout restoration requires its catalog");
    layouts_ = std::make_unique<LayoutController>(characters_, *catalog_, std::move(io), runtime_.removed);
}
void ApplicationCoordinator::AdvanceLayouts(const std::optional<SceneAddress>& scene) {
    if (layouts_)
        layouts_->Advance(scene);
}
void ApplicationCoordinator::CaptureLayouts(bool closing) {
    if (layouts_) {
        if (closing)
            layouts_->Close();
        else
            layouts_->Capture();
    }
}
void ApplicationCoordinator::Execute(CharacterCommand command, CommandReply& reply,
                                     const std::optional<SceneAddress>& scene, const api::WorldFrame& frame,
                                     std::shared_ptr<const ControlSubmission>& control) {
    std::visit(
        [&](auto&& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, LayoutCommand>) {
                if (!layouts_ || !scene)
                    throw std::runtime_error("map layout storage is unavailable");
                if (!value.scene.empty() && value.scene != scene->key)
                    throw std::runtime_error("map changed before layout command was dispatched");
                layouts_->Execute(value, scene->key, reply.serial);
            } else if constexpr (std::is_same_v<T, RequestCatalog>) {
                if (value.refresh)
                    characters_.InvalidateNpcMotionSources();
                RequireCatalog().Request(value.refresh);
            } else if constexpr (std::is_same_v<T, PublishTaskCatalogs>)
                reply.task_catalog_revision = characters_.PublishTaskCatalogs(std::move(value.catalogs));
            else if constexpr (std::is_same_v<T, PublishNpcActionPackages>)
                reply.npc_action_packages_revision =
                    characters_.PublishNpcActionPackages(std::move(value.library));
            else if constexpr (std::is_same_v<T, PrepareSource>)
                reply.source_request = RequireCatalog().Prepare(std::move(value.source));
            else if constexpr (std::is_same_v<T, RetrySource>)
                reply.source_request = RequireCatalog().RetrySource(value.request);
            else if constexpr (std::is_same_v<T, ReleaseSource>)
                RequireCatalog().ReleaseSource(value.request);
            else if constexpr (std::is_same_v<T, RefreshActionDocument>)
                RequireCatalog().RefreshDocument(value.source);
            else if constexpr (std::is_same_v<T, RefreshAbilitySource>)
                RequireCatalog().RefreshAbility(value.ability);
            else if constexpr (std::is_same_v<T, ReadCharacterNpcActions>) {
                reply.character = value.id;
                runtime_.npc_actions(value.id, frame);
            } else if constexpr (std::is_same_v<T, ObserveCharacter>) {
                if (value.id)
                    (void)characters_.Plan(value.id);
                reply.character = value.id;
                runtime_.observe_character(value.id);
            } else if constexpr (std::is_same_v<T, SetCameraPresentations>) {
                if (!runtime_.camera_presentations)
                    throw std::runtime_error("camera presentation visibility unavailable");
                runtime_.camera_presentations(value.enabled);
                camera_presentations_ = value.enabled;
                ++camera_presentations_revision_;
            } else if constexpr (std::is_same_v<T, SetGlobalFollowPolicy>) {
                characters_.SetGlobalFollowPolicy(value.policy);
                ++global_follow_policy_revision_;
            } else if constexpr (std::is_same_v<T, SetFollowFormations>) {
                characters_.SetFollowFormations(std::move(value.library));
                ++follow_formations_revision_;
            } else if constexpr (std::is_same_v<T, ControlCharacterTask>) {
                reply.character = value.id;
                reply.task = characters_.ControlTask(value.id, value.creation, std::move(value.input), frame);
            } else if constexpr (std::is_same_v<T, ReadCharacterControllerActions>) {
                (void)characters_.Plan(value.id);
                reply.character = value.id;
                runtime_.controller_actions(value.id);
            } else if constexpr (std::is_same_v<T, BrowseCharacterActions>) {
                reply.character = value.id;
                const auto& roots = characters_.Plan(value.id).action_sources;
                RequireCatalog().InspectActions(value.id, roots);
                RequireCatalog().InspectVisuals(roots);
            } else if constexpr (std::is_same_v<T, ReplacePreparedCharacter>) {
                auto plan = CharacterPlan::FromPrepared(RequireCatalog().Prepared(value.source_request),
                                                        std::move(value.payload), std::move(value.npc_look_source));
                if (value.expression_profile)
                    plan.expression_profile = std::move(value.expression_profile);
                if (!value.expression_error.empty())
                    plan.expression_error = std::move(value.expression_error);
                plan.local_actions = std::move(value.local_actions);
                plan.local_actions_error = std::move(value.local_actions_error);
                plan.package_locator = std::move(value.package_locator);
                characters_.ReplacePlan(value.id, std::move(plan));
                reply.character = value.id;
                if (runtime_.source_replaced)
                    runtime_.source_replaced(value.id);
                RequireCatalog().InspectActions(value.id, characters_.Plan(value.id).action_sources);
            } else if constexpr (std::is_same_v<T, AddPreparedCharacter>) {
                if (value.near_player) {
                    const auto player = runtime_.player_placement(frame);
                    value.placement = {{player.position.x + value.player_world_offset.x,
                                        player.position.y + value.player_world_offset.y,
                                        player.position.z + value.player_world_offset.z},
                                       player.rotation,
                                       value.placement.snap_to_ground};
                }
                auto plan = CharacterPlan::FromPrepared(RequireCatalog().Prepared(value.source_request),
                                                        std::move(value.payload), std::move(value.npc_look_source));
                if (value.expression_profile)
                    plan.expression_profile = std::move(value.expression_profile);
                if (!value.expression_error.empty())
                    plan.expression_error = std::move(value.expression_error);
                plan.local_actions = std::move(value.local_actions);
                plan.local_actions_error = std::move(value.local_actions_error);
                plan.package_locator = std::move(value.package_locator);
                if (value.transient)
                    plan.persistence = CharacterPersistence::Session;
                if (value.direct_visual && (!plan.alternate || plan.payload || plan.skin))
                    throw std::invalid_argument("direct visual trial requires an official model profile");
                if (value.direct_visual)
                    plan.direct_visual = std::move(value.direct_visual);
                if (!value.task_catalog.empty())
                    characters_.ConfigureTaskCatalog(plan, value.task_catalog);
                Execute(AddCharacter{std::move(plan), std::move(value.scene), std::move(value.action), value.placement},
                        reply, scene, frame, control);
                RequireCatalog().InspectActions(reply.character, characters_.Plan(reply.character).action_sources);
            } else if constexpr (std::is_same_v<T, AddCharacter>) {
                if (value.scene.empty()) {
                    if (!scene)
                        throw std::runtime_error(
                            "current map identity unavailable; supply a saved scene or retry after it is observed");
                    value.scene = scene->key;
                }
                reply.character = characters_.Add(std::move(value.scene), std::move(value.plan),
                                                  std::move(value.action), value.placement, std::move(value.restore));
                if (const auto action = characters_.Status(reply.character).action)
                    reply.action_intent = action->id;
            } else {
                reply.character = value.id;
                if constexpr (std::is_same_v<T, SelectCharacterAction>)
                    reply.action_intent = characters_.Select(value.id, std::move(value.action));
                else if constexpr (std::is_same_v<T, SelectCharacterExpression>)
                    characters_.SelectExpression(value.id, std::move(value.selection));
                else if constexpr (std::is_same_v<T, SetCharacterModelPartVisible>)
                    characters_.SetModelPartVisible(value.id, value.creation, value.renderer, value.visible, frame);
                else if constexpr (std::is_same_v<T, LocalInteractionChoice>)
                    characters_.ChooseInteraction(value.id, value.creation, value.revision, value.choice, value.close, frame);
                else if constexpr (std::is_same_v<T, SelectCatalogAction>) {
                    RequireCatalog().InspectActions(value.id, characters_.Plan(value.id).action_sources);
                    reply.action_intent =
                        characters_.Select(value.id, RequireCatalog().ResolveAction(value.id, value.action));
                } else if constexpr (std::is_same_v<T, EnableCharacter>)
                    characters_.SetEnabled(value.id, value.enabled);
                else if constexpr (std::is_same_v<T, SetCharacterPlaybackRate>)
                    characters_.SetPlaybackRate(value.id, value.rate);
                else if constexpr (std::is_same_v<T, IdleCharacter>) {
                    const auto idle = characters_.Status(value.id).battle_idle_state;
                    if (idle.empty())
                        throw std::runtime_error("official battle idle is unavailable for this source");
                    reply.action_intent = characters_.Select(value.id, {ActionDomain::Battle, BattleIdle{}});
                } else if constexpr (std::is_same_v<T, ReturnToDefaultState>) {
                    characters_.ReturnToDefaultState(value.id);
                    if (const auto action = characters_.Status(value.id).action)
                        reply.action_intent = action->id;
                } else if constexpr (std::is_same_v<T, DeleteCharacter>) {
                    characters_.Delete(value.id);
                    if (catalog_)
                        catalog_->ForgetCharacter(value.id);
                    if (runtime_.removed)
                        runtime_.removed(value.id);
                } else if constexpr (std::is_same_v<T, PlaceCharacter>)
                    control = characters_.Place(value.id, value.pose, value.relative);
                else if constexpr (std::is_same_v<T, LookCharacter>) {
                    if (value.intent.mode == LookMode::Instance &&
                        characters_.Status(value.id).scene != characters_.Status(value.intent.target).scene)
                        throw std::runtime_error("gaze target must belong to the same map");
                    control = characters_.Look(value.id, value.intent);
                } else if constexpr (std::is_same_v<T, FollowCharacter>) {
                    if (value.intent.mode == FollowMode::Instance &&
                        characters_.Status(value.id).scene != characters_.Status(value.intent.target).scene)
                        throw std::runtime_error("follow target must belong to the same map");
                    characters_.SetFollow(value.id, value.intent);
                } else if constexpr (std::is_same_v<T, RebuildCharacter>)
                    characters_.Rebuild(value.id);
                else
                    static_assert(std::is_same_v<T, void>, "unhandled character command");
            }
        },
        std::move(command));
    reply.accepted = true; // intent accepted, NOT actor created or animation seen
}

void ApplicationCoordinator::ObserveOperations(bool closing) {
    std::vector<SceneCharacterStatus> characters;
    std::set<std::uint64_t> ids;
    for (const auto& item : operations_.Snapshot().entries) {
        const auto& operation = item.second;
        if (!operation.Terminal() && operation.character && operation.kind != OperationKind::Placement &&
            operation.kind != OperationKind::Gaze)
            ids.insert(operation.character);
    }
    for (auto id : ids)
        if (characters_.Contains(id))
            characters.push_back(characters_.Status(id));
    const auto catalog = catalog_ ? catalog_->Snapshot() : nullptr;
    operations_.Observe(characters, catalog.get(), closing);
}

void ApplicationCoordinator::Dispatch(ApplicationService::PendingCommand& pending,
                                      const std::optional<SceneAddress>& scene, const api::WorldFrame& frame,
                                      bool closing) {
    // Preserve receipts before a later command replaces the latest intent.
    ObserveOperations(closing);
    CommandReply reply;
    reply.serial = pending.serial;
    const auto kind = pending.command.index();
    const auto operation_kind = OperationFor(pending.command);
    std::shared_ptr<const ControlSubmission> control;
    try {
        if (closing)
            throw std::runtime_error("command cancelled by host shutdown");
        // A pending replacement and an edit of that SAME layout cannot both
        // own its contents. Discovery/diagnostics and other maps remain usable.
        if (layouts_) {
            const auto target = EditedLayout(pending.command, characters_, scene);
            if (target && layouts_->Replacing(*target))
                throw std::runtime_error("this map is restoring its layout; edit after replacement completes");
        }
        Execute(std::move(pending.command), reply, scene, frame, control);
    } catch (const std::exception& error) {
        reply.error = error.what();
    } catch (...) {
        reply.error = "unknown framework command failure";
    }
    if (operation_kind) {
        OperationStatus operation;
        operation.id = reply.serial;
        operation.kind = *operation_kind;
        operation.character = reply.character;
        operation.source_request = reply.source_request;
        operation.action_intent = reply.action_intent;
        if (reply.accepted && reply.character)
            operation.revision = characters_.Status(reply.character).revision;
        if (!reply.accepted) {
            operation.phase = closing ? OperationPhase::Cancelled : OperationPhase::Failed;
            operation.detail = reply.error;
        }
        operations_.Add(std::move(operation), std::move(control));
        reply.operation = reply.serial;
    }
    Trace("command=" + std::to_string(reply.serial) + " kind=" + std::to_string(kind) + " accepted=" +
          std::to_string(reply.accepted) + " character=" + std::to_string(reply.character) + " error=" + reply.error);
    try {
        application_.Deliver(pending, std::move(reply));
    } catch (...) {
        Trace("command reply receiver failed; command is not retried");
    }
}
void ApplicationCoordinator::Populate(ApplicationSnapshot& out) {
    out.camera_presentations = camera_presentations_;
    out.camera_presentations_revision = camera_presentations_revision_;
    out.global_follow_policy = characters_.GlobalFollowPolicy();
    out.global_follow_policy_revision = global_follow_policy_revision_;
    out.follow_formations = characters_.FollowFormations();
    out.follow_formations_revision = follow_formations_revision_;
    out.catalog = catalog_ ? catalog_->Snapshot() : nullptr;
    out.characters.clear();
    for (auto id : characters_.Ids())
        out.characters.push_back(characters_.Status(id));
    operations_.Observe(out.characters, out.catalog.get(), out.closing);
    out.operations = operations_.Snapshot();
    if (layouts_)
        out.layouts = layouts_->Snapshot();
}
}
