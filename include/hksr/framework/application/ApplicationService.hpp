#pragma once
#include <hksr/framework/application/OperationStatus.hpp>
#include <hksr/framework/catalog/CatalogSnapshot.hpp>
#include <hksr/framework/character/CharacterPlan.hpp>
#include <hksr/framework/character/CharacterRestoreState.hpp>
#include <hksr/framework/character/FollowFormation.hpp>
#include <hksr/framework/character/SceneCharacterState.hpp>
#include <hksr/framework/application/ApplicationEvents.hpp>
#include <hksr/framework/tasks/TaskControlTypes.hpp>
#include <hksr/framework/presentation/scene/VisualProgramLibrary.hpp>
#include <hksr/framework/layout/LayoutState.hpp>
#include <hksr/animation/AnimatorCatalog.hpp>
#include <deque>
#include <functional>
#include <mutex>
#include <variant>
#include <condition_variable>
#include <chrono>

namespace hksr::framework {
struct AddCharacter {
    CharacterPlan plan;
    std::string scene;
    std::optional<PlacedAction> action;
    CharacterPlacement placement;
    CharacterRestoreState restore;
};
struct SelectCharacterAction {
    std::uint64_t id;
    PlacedAction action;
};
struct SelectCharacterExpression {
    std::uint64_t id;
    ExpressionSelection selection;
};
struct SetCharacterPackageSetting {
    std::uint64_t id, creation;
    std::string setting_id;
    PackageSettingValue value;
};
struct LocalInteractionChoice {
    std::uint64_t id, creation, revision;
    std::optional<std::size_t> choice;
    bool close = false;
};
struct SelectCatalogAction {
    std::uint64_t id;
    CatalogActionSelection action;
};
struct EnableCharacter {
    std::uint64_t id;
    bool enabled;
};
struct RebuildCharacter {
    std::uint64_t id;
};
struct DeleteCharacter {
    std::uint64_t id;
};
struct IdleCharacter {
    std::uint64_t id;
};
struct RequestCatalog {
    bool refresh = false;
};
struct PrepareSource {
    BrowseSource source;
};
struct RetrySource {
    std::uint64_t request;
};
struct ReleaseSource {
    std::uint64_t request;
};
struct RefreshActionDocument {
    ActionSourceKey source;
};
struct RefreshAbilitySource {
    std::string ability;
};
struct AddPreparedCharacter {
    std::uint64_t source_request = 0;
    std::string scene;
    std::optional<PlacedAction> action;
    CharacterPlacement placement;
    std::shared_ptr<const ModelAssetInput> payload;
    std::string npc_look_source;
    bool near_player = false;
    api::Position3 player_world_offset{2, 0, 0};
    bool transient = false;
    std::string task_catalog; // explicit per-instance development preview
    std::shared_ptr<const ExpressionProfileInput> expression_profile;
    std::string expression_error;
    std::shared_ptr<const NpcActionPackage> local_actions;
    std::string local_actions_error;
    std::optional<PackageLocator> package_locator;
    std::optional<DirectVisualSource> direct_visual;
};
struct ReadCharacterNpcActions {
    std::uint64_t id;
};
struct ReplacePreparedCharacter {
    std::uint64_t id = 0, source_request = 0;
    std::shared_ptr<const ModelAssetInput> payload;
    std::string npc_look_source;
    std::shared_ptr<const ExpressionProfileInput> expression_profile;
    std::string expression_error;
    std::shared_ptr<const NpcActionPackage> local_actions;
    std::string local_actions_error;
    std::optional<PackageLocator> package_locator;
};
struct BrowseCharacterActions {
    std::uint64_t id;
};
struct PlaceCharacter {
    std::uint64_t id;
    CharacterPlacement pose;
    bool relative = false;
};
struct LookCharacter {
    std::uint64_t id;
    LookIntent intent;
};
struct FollowCharacter {
    std::uint64_t id;
    FollowIntent intent;
};
struct SetGlobalFollowPolicy {
    FollowPolicy policy;
};
struct SetFollowFormations {
    FollowFormationLibrary library;
};
struct ReturnToDefaultState {
    std::uint64_t id;
};
struct SetCharacterPlaybackRate {
    std::uint64_t id;
    unsigned rate = 1;
};
struct ReadCharacterControllerActions {
    std::uint64_t id;
}; // explicit development query
struct ObserveCharacter {
    std::uint64_t id;
}; // development observation only; zero clears
struct SetCameraPresentations {
    bool enabled = false;
};
struct PublishTaskCatalogs {
    TaskCatalogInputs catalogs;
}; // parsed off the official frame
struct ControlCharacterTask {
    std::uint64_t id = 0, creation = 0;
    TaskControlInput input;
};
struct PublishNpcActionPackages {
    std::shared_ptr<const NpcActionLibrary> library;
};
using CharacterCommand =
    std::variant<AddCharacter, SelectCharacterAction, EnableCharacter, RebuildCharacter, RequestCatalog,
                 PrepareSource, RetrySource, ReleaseSource, RefreshActionDocument, RefreshAbilitySource,
                 AddPreparedCharacter, ReplacePreparedCharacter, ReadCharacterNpcActions,
                 BrowseCharacterActions, PlaceCharacter, LookCharacter, FollowCharacter, SetGlobalFollowPolicy,
                 SetFollowFormations, ReturnToDefaultState, ReadCharacterControllerActions,
                 SelectCatalogAction, ObserveCharacter, DeleteCharacter, IdleCharacter, LayoutCommand,
                 ControlCharacterTask, SetCameraPresentations, PublishTaskCatalogs, SetCharacterPlaybackRate,
                 PublishNpcActionPackages, SelectCharacterExpression, LocalInteractionChoice,
                 SetCharacterPackageSetting>;
struct CommandReply {
    std::uint64_t serial = 0, character = 0;
    bool accepted = false;
    std::string error;
    std::uint64_t source_request = 0, action_intent = 0, operation = 0;
    std::optional<TaskControlResult> task;
    std::uint64_t task_catalog_revision = 0;
    std::uint64_t npc_action_packages_revision = 0;
};
struct CharacterNpcActions {
    std::uint64_t creation = 0;
    api::NpcMotionSources source;
};
struct CharacterControllerActions {
    std::uint64_t creation = 0;
    std::map<ActionDomain, api::ControllerCatalog> domains;
    // Selected actor only: cheap membership checks for referenced body states,
    // independently of the optional complete development controller inventory.
    std::optional<ActionDomain> checked_domain;
    std::uint64_t checked_model_epoch = 0;
    std::map<std::pair<int, std::string>, api::Observed<bool>> checked_states;
};
struct ApplicationSnapshot {
    bool prepared = false, closing = false, closed = false;
    bool camera_presentations = false;
    std::uint64_t camera_presentations_revision = 0;
    FollowPolicy global_follow_policy;
    std::uint64_t global_follow_policy_revision = 0;
    FollowFormationLibrary follow_formations = DefaultFollowFormationLibrary();
    std::uint64_t follow_formations_revision = 0;
    std::optional<SceneAddress> scene;
    std::vector<SceneCharacterStatus> characters;
    std::vector<std::string> binding_errors;
    std::string map_error;
    std::shared_ptr<const CatalogSnapshot> catalog;
    std::map<std::uint64_t, std::shared_ptr<const CharacterNpcActions>> npc_actions;
    std::map<std::uint64_t, std::shared_ptr<const CharacterControllerActions>> controller_actions;
    std::string controller_catalog_error;
    OperationSnapshot operations;
    LayoutSnapshot layouts;
};
struct ApplicationUpdates {
    ApplicationChangeLog changes;
    ApplicationSnapshot snapshot;
};

// Shared value boundary for UI, development control and future HTTP. It owns
// no engine objects, metadata, hooks, renderer, network or game-thread runner.
// Producers may Post/read concurrently. The coordinator drains one batch on
// the official frame and publishes copied values; callbacks execute unlocked.
class ApplicationService {
  public:
    explicit ApplicationService(std::size_t retained_events = 256) : events_(retained_events) {}
    using ReplySink = std::function<void(const CommandReply&)>;
    struct PendingCommand {
        std::uint64_t serial;
        CharacterCommand command;
        ReplySink reply;
    };
    std::uint64_t Post(CharacterCommand, ReplySink reply = {});
    std::vector<CommandReply> TakeReplies(); // menu-owned replies only
    ApplicationSnapshot Snapshot() const;
    // One lock pairs a snapshot with its cursor. Initial/out-of-retention
    // cursors request a full reset. Events invalidate resources in this latest
    // snapshot; they do not promise every intermediate animation state.
    ApplicationUpdates ReadUpdates(std::optional<ApplicationCursor> after = {}) const;
    // Transport workers only; never call from the official-frame coordinator.
    ApplicationUpdates WaitUpdates(ApplicationCursor after, std::chrono::milliseconds timeout) const;
    // Lightweight timed wait for streaming transports checking their own stop
    // state. Does not copy unchanged actors/catalogs on every timeout. After a
    // wake, ReadUpdates(after) atomically obtains the latest values and cursor.
    bool WaitForChange(const ApplicationCursor& after, std::chrono::milliseconds timeout) const;

    // Coordinator side. Closing is irreversible; it rejects future posts but
    // returns already queued work for explicit cancellation replies.
    std::deque<PendingCommand> TakeCommands(bool closing);
    void Publish(ApplicationSnapshot);
    void Deliver(const PendingCommand&, CommandReply); // callback exceptions reach coordinator
  private:
    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    std::uint64_t next_ = 0;
    bool closing_ = false;
    std::deque<PendingCommand> commands_;
    std::vector<CommandReply> replies_;
    ApplicationSnapshot snapshot_;
    ApplicationEvents events_;
};
}
