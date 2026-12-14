#pragma once
#include <hksr/framework/character/SceneCharacterState.hpp>
#include <hksr/framework/character/CharacterRestoreState.hpp>
#include <hksr/framework/character/CharacterSession.hpp>
#include <hksr/framework/character/CharacterControls.hpp>
#include <hksr/framework/character/FollowController.hpp>
#include <hksr/control/ExplorationNavigation.hpp>
#include <hksr/framework/presentation/scene/VisualProgramLibrary.hpp>
#include <hksr/framework/presentation/scene/VisualProgramBindings.hpp>
#include <hksr/framework/tasks/TaskContextRegistry.hpp>
#include <hksr/entity/MapNpcInputs.hpp>
#include <hksr/presentation/PresentationContext.hpp>
#include <hksr/runtime/OperationTrace.hpp>
#include <hksr/presentation/audio/OwnedSoundRequest.hpp>
#include <map>
#include <set>

namespace hksr::framework {
class ControlSubmission;
// Saved user intent is separate from creation epochs. All methods execute on
// the official thread; UI only receives copied Status results. No registry
// destructor calls the game. Shutdown must drain sessions before unloading.
class SceneCharacters {
  public:
    // Receives a session ALREADY owned by the registry. Prepare private SDK
    // creation inputs and call session.Create; even a callback exception after
    // Create leaves the partial epoch owned and serviced for cleanup.
    using Create = std::function<void(CharacterSession&, const api::WorldFrame&, const SceneCreation&)>;
    SceneCharacters(CharacterSessionServices services, Create create)
        : services_(std::move(services)), create_(std::move(create)) {}
    // Production bridge to the SDK's private NPC input factory.
    // No engine work occurs in the constructor.
    explicit SceneCharacters(CharacterSessionServices services);
    SceneCharacters(const SceneCharacters&) = delete;
    SceneCharacters& operator=(const SceneCharacters&) = delete;
    std::uint64_t Add(std::string scene, CharacterPlan plan, std::optional<PlacedAction> action = {},
                      CharacterPlacement placement = {}, CharacterRestoreState restore = {});
    std::uint64_t Select(std::uint64_t id, PlacedAction action);
    void ReturnToDefaultState(std::uint64_t id);
    // Owned task control; persistent instances retain the current task identity.
    TaskControlResult ControlTask(std::uint64_t id, std::uint64_t creation, TaskControlInput, const api::WorldFrame&);
    void SetEnabled(std::uint64_t id, bool enabled); // explicit suspension, not deletion
    void SetPlaybackRate(std::uint64_t id, unsigned rate);
    void Delete(std::uint64_t id); // forget intent only after owned resources drain
    bool Contains(std::uint64_t id) const {
        return entries_.count(id) != 0;
    }
    const std::optional<PlacedAction>& DesiredAction(std::uint64_t id) const {
        return entries_.at(id).action;
    }
    void Rebuild(std::uint64_t id); // explicit retry/new creation, not automatic failure retry
    // Keep the user instance, scene, pose, enable flag and look intent. Retire
    // its old entity through the normal lifecycle; never replay old-source actions.
    void ReplacePlan(std::uint64_t id, CharacterPlan plan, CharacterRestoreState restore = {});
    CharacterRestoreState CaptureRestoreState(std::uint64_t id) const;
    void ConfigureControls(api::PresentationContext::ControlFactory create,
                           api::PresentationContext::PlayerResolver player) {
        create_controls_ = std::move(create);
        player_ = std::move(player);
    }
    void ConfigureProfiles(std::shared_ptr<const PresentationProfiles> profiles) {
        profiles_ = std::move(profiles);
    }
    std::uint64_t PublishNpcActionPackages(std::shared_ptr<const NpcActionLibrary>);
    void CheckNpcPackageSelection(const NpcPackageSelection &) const;
    void InvalidateNpcMotionSource(std::uint64_t id);
    void InvalidateNpcMotionSources();
    void SelectExpression(std::uint64_t id, ExpressionSelection);
    void SetPackageSetting(std::uint64_t id, std::uint64_t creation, std::string_view setting_id,
                           const PackageSettingValue& value, const api::WorldFrame& frame);
    void ChooseInteraction(std::uint64_t id, std::uint64_t creation, std::uint64_t revision,
                           std::optional<std::size_t> choice, bool close, const api::WorldFrame&);
    void ConfigureLocalInteraction(std::function<api::PlacementSnapshot(const api::WorldFrame&)> player,
                                   std::function<std::optional<api::Position3>(api::Position3)> project,
                                   std::function<std::vector<api::Position3>(api::Position3, api::Position3)> path,
                                   std::function<std::optional<api::Position3>(api::Position3, float)> sample = {}) {
        interaction_player_ = std::move(player);
        interaction_project_ = std::move(project);
        interaction_path_ = std::move(path);
        interaction_sample_ = std::move(sample);
    }
    void ConfigureExplorationNavigation(api::ExplorationNavigationSession::Factory create) {
        create_exploration_navigation_ = std::move(create);
    }
    void SetFollow(std::uint64_t id, FollowIntent intent);
    void SetGlobalFollowPolicy(FollowPolicy policy);
    const FollowPolicy& GlobalFollowPolicy() const {
        return global_follow_policy_;
    }
    void SetFollowFormations(FollowFormationLibrary library);
    void SetActiveFollowFormation(const std::string& id);
    const FollowFormationLibrary& FollowFormations() const {
        return follow_formations_;
    }
    void ConfigurePrograms(VisualProgramLibrary programs, VisualProgramProviders providers = {});
    // Publish candidates for subsequent previews; existing plans retain their
    // immutable inputs, resources and original source-default bindings.
    std::uint64_t PublishTaskCatalogs(TaskCatalogInputs);
    // Select a catalog for a new session-only instance, before any native work.
    void ConfigureTaskPreview(CharacterPlan&, const std::string& catalog) const;
    void ConfigureTaskCatalog(CharacterPlan&, const std::string& catalog) const;
    std::optional<TaskSelection> CaptureTask(std::uint64_t id) const;
    void RestoreTask(std::uint64_t id, TaskSelection);
    // Manual pose only. Script-owned contributions are captured with their visual contexts.
    std::optional<TaskVisualReaction> CaptureVisualReaction(std::uint64_t id) const;
    void RestoreVisualReaction(std::uint64_t id, TaskVisualReaction);
    void ConfigureTiming(api::OperationTrace::Sink sink) {
        timing_ = std::move(sink);
    }
    void EnableTiming(bool enabled) {
        timing_enabled_ = enabled;
    }
    std::shared_ptr<const ControlSubmission> Place(std::uint64_t id, CharacterPlacement pose, bool relative);
    std::shared_ptr<const ControlSubmission> Look(std::uint64_t id, LookIntent intent);
    void Shutdown();
    void Service(const api::WorldFrame& frame, const std::optional<SceneAddress>& scene, AppearanceServices appearance,
                 api::AnimationInputTypes types);
    SceneCharacterStatus Status(std::uint64_t id) const;
    std::vector<std::uint64_t> Ids() const;
    // Borrowed only for this official-thread call; never publish to UI.
    const CharacterSession* Active(std::uint64_t id, const api::WorldFrame& frame) const;
    const CharacterPlan& Plan(std::uint64_t id) const {
        return entries_.at(id).plan;
    }
    std::optional<VisualProgramSnapshot> CaptureVisualProgram(std::uint64_t id) const;
    void RestoreVisualProgram(std::uint64_t id, VisualProgramSnapshot);
    void CheckVisualRestore(CharacterPlan, const VisualProgramSnapshot&) const;
    bool Closed() const;
    std::size_t PendingInputReleases() const {
        return creation_inputs_.size();
    }

  private:
    std::shared_ptr<const NpcActionLibrary> npc_action_library_ = std::make_shared<const NpcActionLibrary>();
    void CheckNpcPackageSelection(const NpcPackageSelection &, const NpcActionLibrary &) const;
    ActionRequest BindNpcMotion(ActionRequest, const CharacterPlan&) const;
    struct InteractionState {
        LocalInteractionView view;
        std::string node;
        std::set<std::string> flags;
        std::vector<std::size_t> choices;
        std::vector<std::unique_ptr<api::OwnedSoundRequest>> sounds;
        bool action = false, expression = false;
    };
    struct FollowRuntime {
        std::unique_ptr<api::ExplorationNavigationSession> navigation;
        FollowController controller;
        FollowStatus status;
        api::GameEntity* last_player_entity = nullptr;
        std::optional<api::Position3> last_player_pos;
        api::ExplorationMovementProfile self_profile;
        api::ExplorationMovementProfile target_profile;
        api::GameEntity* target_profile_entity = nullptr;
        float profile_retry_cooldown = 0.f;
        float off_mesh_snap_cooldown = 0.f;
        float off_mesh_stuck_seconds = 0.f;
        bool braking_for_action = false;
        float brake_elapsed = 0.f;
    };
    struct Epoch {
        std::unique_ptr<CharacterSession> session;
        api::GameWorld* world = nullptr;
        std::uint64_t incarnation = 0, revision = 0;
        std::unique_ptr<CharacterControls> controls;
        std::uint64_t action_intent = 0, session_action = 0;
        std::uint64_t creation = 0;
        std::unique_ptr<InteractionState> interaction;
        std::unique_ptr<FollowRuntime> follow;
        bool auto_gaze_nearby = false;
    };
    struct Entry {
        enum class IntentOwner { Action, Task };
        IntentOwner intent_owner = IntentOwner::Action;
        CharacterPlan plan;
        CharacterRestoreState restore;
        CharacterPlacement placement;
        std::optional<PlacedAction> action;
        SceneCharacterStatus status;
        std::uint64_t revision = 1;
        std::uint64_t failed_revision = 0;
        std::string creation_error;
        std::uint64_t next_action = 0, action_intent = 0;
        std::string action_error;
        std::string visual_restore_error;
        std::optional<TaskSelection> pending_task;
        bool pending_task_finish = false;
        bool return_to_default_pending = false;
        std::uint64_t task_revision = 0;
        std::string task_preparation_error;
        api::GameWorld* attempted_world = nullptr;
        std::uint64_t attempted_incarnation = 0, attempted_revision = 0;
        std::optional<Epoch> active;
        std::vector<Epoch> retired;
        LookIntent look;
        std::shared_ptr<ControlSubmission> look_submission;
        FollowIntent follow;
        std::shared_ptr<ActorMovementController> placement_intent;
    };
    void Retire(Entry& entry);
    void SaveVisualState(Entry& entry);
    Entry& Edit(std::uint64_t id);
    static bool LiveEntities(const Epoch& epoch);
    CharacterSessionServices services_;
    Create create_;
    struct CreationInput {
        std::uint64_t character;
        std::unique_ptr<api::MapNpcInputs> value;
    };
    std::vector<CreationInput> creation_inputs_;
    std::map<std::uint64_t, Entry> entries_;
    api::OperationTrace::Sink timing_;
    bool timing_enabled_ = false;
    std::uint64_t next_ = 0;
    bool closing_ = false, servicing_ = false;
    api::PresentationContext::ControlFactory create_controls_;
    api::PresentationContext::PlayerResolver player_;
    std::shared_ptr<const PresentationProfiles> profiles_;
    VisualProgramLibrary programs_;
    VisualProgramProviders program_providers_;
    std::shared_ptr<TaskContextRegistry> task_contexts_ = std::make_shared<TaskContextRegistry>();
    std::uint64_t task_catalog_revision_ = 0;
    void BindProfile(CharacterPlan& plan) const;
    VisualProgramBindings BindProgram(std::uint64_t id, const CharacterPlan&) const;
    api::EntityOrigin VisualTarget(std::uint64_t id) const;
    std::shared_ptr<HitInbox> HitTarget(api::EntityOrigin) const;
    void SubmitAction(Entry&, const api::WorldFrame* frame = nullptr);
    bool EnsureMovementStoppedForAction(Entry&, const api::WorldFrame* frame);
    ActionRequest DefaultIdleAction(const Entry&) const;
    void ServiceFollow(Entry&, const api::WorldFrame&, bool ready, std::optional<api::PlacementSnapshot>& player,
                       const std::optional<FormationFramePlan>& formation_plan,
                       const std::vector<std::pair<std::uint64_t, api::Position3>>& follower_positions);
    void PrepareFollowFormationFrame(const api::WorldFrame& frame, const std::optional<SceneAddress>& scene,
                                     std::optional<api::PlacementSnapshot>& player,
                                     std::optional<FormationFramePlan>& out_plan,
                                     std::vector<std::pair<std::uint64_t, api::Position3>>& out_positions);
    void ServiceInteraction(Entry&, const api::WorldFrame&, bool ready, std::optional<api::PlacementSnapshot>& player);
    void ServiceAutoGaze(Entry&, const api::WorldFrame&, bool ready, std::optional<api::PlacementSnapshot>& player);
    void ApplyInteractionCue(Entry&, const LocalInteractionCue&);
    void QueueInteractionAction(Entry&, const NpcPackageSelection&);
    void SetInteractionNode(Entry&, std::string);
    void RestoreInteraction(Entry&);
    static bool ServiceInteractionSounds(InteractionState*, bool alive);
    bool PrepareDomain(Entry&, ActionDomain);
    std::optional<TaskControlResult> SubmitTask(Entry&, const api::WorldFrame* frame = nullptr);
    std::function<api::PlacementSnapshot(const api::WorldFrame&)> interaction_player_;
    std::function<std::optional<api::Position3>(api::Position3)> interaction_project_;
    std::function<std::vector<api::Position3>(api::Position3, api::Position3)> interaction_path_;
    std::function<std::optional<api::Position3>(api::Position3, float)> interaction_sample_;
    api::ExplorationNavigationSession::Factory create_exploration_navigation_;
    FollowPolicy global_follow_policy_;
    FollowFormationLibrary follow_formations_ = DefaultFollowFormationLibrary();
    FormationHeadingTracker player_formation_tracker_;
};
}
