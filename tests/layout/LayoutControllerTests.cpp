#include "../support/LegacyScriptFixture.hpp"
#include <hksr/framework/layout/LayoutController.hpp>
#include <hksr/framework/layout/LayoutStorage.hpp>
#include <hksr/bindings/PresentationBindings.hpp>
#include <hksr/framework/character/SceneCharacters.hpp>
#include <hksr/framework/host/RuntimeServices.hpp>
#include <hksr/framework/presentation/scene/VisualProgramRuntime.hpp>
#include <hksr/framework/tasks/TaskCatalog.hpp>
#include "../../src/host/StopDrain.hpp"
#include <Windows.h>
#include <fstream>
#include <stdexcept>

namespace {
void Check(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
struct NoObjects final : hksr::api::ManagedObjects {
    hksr::api::ObjectResult NewStringUtf8(const char*) override {
        throw std::runtime_error("unexpected engine call");
    }
    hksr::api::ObjectResult AllocateObject(const char*, const char*) override {
        throw std::runtime_error("unexpected engine call");
    }
    hksr::api::ObjectResult ManagedType(const char*, const char*) override {
        throw std::runtime_error("unexpected engine call");
    }
};
struct DelayedAbilities final : hksr::api::AbilitySourceRead {
    bool& ready;
    explicit DelayedAbilities(bool& value) : ready(value) {}
    void Advance(std::uint32_t) override {}
    void Cancel() override {
        ready = true;
    }
    bool Done() const override {
        return ready;
    }
    hksr::api::AbilitySources Take() override {
        return {};
    }
    hksr::api::CompletedAbilitySources DrainCompleted() override {
        return {};
    }
};
}
void TestLayoutController() {
    using namespace hksr::framework;
    namespace api = hksr::api;
    const auto folder =
        std::filesystem::temp_directory_path() /
        ("hksr-layout-controller-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code e;
            std::filesystem::remove_all(path, e);
        }
    } cleanup{folder};
    NoObjects objects;
    api::PresentationBindings bindings;
    int info = 0;
    const auto retain = +[](void*, int, void*) -> int { throw std::runtime_error("unexpected retain"); };
    const auto target = +[](int, void*) -> void* { throw std::runtime_error("unexpected target"); };
    const auto release = +[](int, void*) { throw std::runtime_error("unexpected free"); };
    bindings.references = {{reinterpret_cast<void*>(retain), &info},
                           {reinterpret_cast<void*>(target), &info},
                           {reinterpret_cast<void*>(release), &info},
                           {},
                           {}};
    RuntimeServices runtime(objects, std::make_unique<hksr::api::PresentationContext>(objects, bindings));
    CatalogReaders readers;
    readers.characters = [] {
        api::CharacterCatalog c;
        c.npcs.enumerated = c.players.enumerated = c.avatars.enumerated = true;
        c.npcs.rows = {{77, "npc/config", "npc/model"}};
        c.players.rows = {{11, 91, 0, 0, "player/config", "player.prefab"}};
        c.avatars.rows = {{91, "battle/config", "battle.prefab"}};
        return c;
    };
    readers.document = [](auto kind, const auto& path) {
        api::ActionConfigInput a;
        a.kind = kind;
        a.path = path;
        a.loaded = true;
        a.presentation = {path, {true, "OfficialIdle", {}}, {true, {}, {}}, {true, {}, {}}};
        a.states = {{kind == api::ActionConfigKind::Battle ? "OfficialIdle" : "IdleShow", "declared"}};
        if (kind == api::ActionConfigKind::Battle)
            a.abilities = {{"SlowUnrelatedAttack", "AbilityList[0]"}};
        return a;
    };
    bool abilities_ready = false;
    readers.begin_abilities = [&](const auto&) { return std::make_unique<DelayedAbilities>(abilities_ready); };
    int visual_reads = 0;
    readers.visuals = [&](const std::string& path) {
        ++visual_reads;
        api::VisualConfigSources out;
        out.character_config = path;
        out.context_available = true;
        out.defaults.source = "global";
        out.defaults.loaded = true;
        out.defaults.behaviors.enumerated = true;
        out.expression_transition = {true, 0.2f, {}};
        api::VisualBehaviorInput row;
        row.flag = {true, 28, {}};
        row.emotion = {true, "Emo_Stun", {}};
        row.occur.resolved_state = {true, "Stagger", {}};
        row.loop.resolved_state = {true, "Stagger_Loop", {}};
        row.recover.resolved_state = {true, "Stagger_Recover", {}};
        row.occur.transition = row.loop.transition = row.recover.transition = {true, 0.15f, {}};
        out.defaults.behaviors.rows.push_back(row);
        return out;
    };
    SceneLayout saved;
    saved.scene = "mapA";
    SavedCharacter a;
    a.key = 90;
    a.source = BrowseNpc{77};
    a.enabled = false;
    a.placement = {{1, 2, 3}, {0, 0, 0, 1}};
    a.action = NpcMotion{123};
    auto b = a;
    b.key = 91;
    b.look = {LookMode::Instance, 90, {}};
    b.source = BrowsePlayer{{11, 0, 0}};
    b.action = SavedConfiguredAction{ActionDomain::Battle, "OfficialIdle"};
    VisualContextSnapshot visual;
    visual.name = "phase";
    visual.inputs.targets["Target"] = 90;
    b.restore.visual_state = VisualProgramSnapshot{"saved-program", {}, {visual}};
    saved.characters = {a, b};
    LayoutStorage store(folder);
    store.SaveCurrent(saved);
    store.SaveNamed("first", saved);
    auto io = std::make_shared<LayoutIo>(folder);
    CatalogBrowser catalog(readers);
    SceneCharacters registry(runtime.Sessions(), SceneCharacters::Create{});
    auto visual_input = std::make_shared<VisualProgramInput>();
    visual_input->program = std::make_shared<VisualProgram>(ParseLegacyVisualProgram(R"({
        "format":"hksr.visual-program","id":"saved-program","source":"battle/config","scope":"scene","effects":{},
        "contexts":{"phase":{"restore":[]}},"actions":{"idle":{"state":"OfficialIdle","restart":true}}})"));
    registry.ConfigurePrograms({{{"battle/config", visual_input}}, {}});
    unsigned removed = 0;
    LayoutController controller(registry, catalog, io, [&](auto) { ++removed; });
    const SceneAddress mapA{"mapA", 1}, mapB{"mapB", 2};
    auto tick = [&](const SceneAddress& scene) {
        io->Pump();
        controller.Advance(scene);
        catalog.Advance(0);
        registry.Service({}, scene, runtime.Appearance(), {});
        controller.Capture(true);
    };
    controller.Advance(mapA);
    controller.Capture(true);
    io->Pump();
    Check(store.Current("mapA")->characters.size() == 2, "startup empty state overwrote saved layout");
    for (unsigned i = 0; i < 32; ++i)
        tick(mapA);
    Check(registry.Ids().empty(), "default idle bypassed the same domain completion required by other actions");
    Check(store.Current("mapA")->characters.size() == 2, "pending action preparation overwrote saved layout");
    abilities_ready = true;
    for (unsigned i = 0; i < 32; ++i)
        tick(mapA);
    auto ids = registry.Ids();
    Check(ids.size() == 2 && ids[0] != 90, "layout identities were not remapped");
    Check(registry.Status(ids[1]).look.target == ids[0], "layout gaze target was not remapped");
    Check(registry.CaptureVisualProgram(ids[1])->contexts[0].inputs.targets.at("Target") == ids[0],
          "visual context target was not remapped");
    Check(controller.Snapshot().maps.at("mapA").phase == LayoutPhase::Ready, "disabled layout did not finish");
    Check(std::get<NpcMotion>(registry.DesiredAction(ids[0])->request).id == 123, "saved action missing");
    Check(registry.Plan(ids[1]).alternate && registry.Plan(ids[1]).package.appearance &&
              std::get<FreeStyleState>(registry.DesiredAction(ids[1])->request).name == "OfficialIdle",
          "official player battle layout not re-resolved");
    io->Pump();
    controller.Advance(mapA);
    auto status = controller.Snapshot().maps.at("mapA");
    Check(status.saved_revision == status.revision && status.revision > 0, "write acknowledgement missing");
    for (unsigned refresh = 0; refresh < 2; ++refresh) {
        controller.Execute({LayoutOperation::Refresh}, "mapA", 20 + refresh);
        Check(controller.Snapshot().maps.at("mapA").phase == LayoutPhase::Io &&
                  controller.Snapshot().maps.at("mapA").operation == LayoutActivity::Refresh,
              "refresh publishes its typed IO activity");
        io->Pump();
        controller.Advance(mapA);
        Check(controller.Snapshot().maps.at("mapA").names == std::vector<std::string>{"first"},
              "refresh consumed its list twice");
        Check(store.Names("mapA") == std::vector<std::string>{"first"}, "refresh changed snapshot files");
    }
    const auto locked = CreateFileW((folder / "map-mapA" / "current.json").c_str(), GENERIC_READ, FILE_SHARE_READ,
                                    nullptr, OPEN_EXISTING, 0, nullptr);
    Check(locked != INVALID_HANDLE_VALUE, "could not simulate write rejection");
    registry.Select(ids[0], {ActionDomain::Exploration, NpcMotion{321}});
    controller.Capture(true);
    io->Pump();
    controller.Advance(mapA);
    status = controller.Snapshot().maps.at("mapA");
    CloseHandle(locked);
    Check(!status.storage_error.empty() && status.saved_revision < status.revision,
          "write failure was reported as saved");
    Check(std::get<NpcMotion>(*store.Current("mapA")->characters[0].action).id == 123,
          "failed atomic write destroyed prior state");
    controller.Execute({LayoutOperation::RetryCurrent}, "mapA", 9);
    io->Pump();
    controller.Advance(mapA);
    status = controller.Snapshot().maps.at("mapA");
    Check(status.storage_error.empty() && status.saved_revision == status.revision, "explicit save retry failed");
    tick(mapB);
    tick(mapB);
    tick(mapA);
    tick(mapA);
    Check(registry.Ids() == ids, "same-process map return rebuilt logical instances from disk");

    // Fully prepare an invalid source BEFORE deleting any current actors.
    auto invalid = saved;
    invalid.characters[1].source = BrowseNpc{999};
    store.SaveNamed("invalid", invalid);
    controller.Execute({LayoutOperation::Load, "invalid"}, "mapA", 10);
    for (unsigned i = 0; i < 10; ++i)
        tick(mapA);
    Check(registry.Ids() == ids && removed == 0, "failed source preparation destroyed old layout");
    Check(!controller.Snapshot().maps.at("mapA").error.empty(), "failed restore has no diagnostic");
    invalid = saved;
    invalid.characters[1].restore.visual_state->program = "not-configured";
    store.SaveNamed("invalid-program", invalid);
    controller.Execute({LayoutOperation::Load, "invalid-program"}, "mapA", 12);
    for (unsigned i = 0; i < 10; ++i)
        tick(mapA);
    Check(registry.Ids() == ids && removed == 0 && !controller.Snapshot().maps.at("mapA").error.empty(),
          "unavailable visual program destroyed the current layout");
    CharacterPlan temporary;
    temporary.package.npc_id = 77;
    temporary.persistence = CharacterPersistence::Session;
    const auto preview = registry.Add("mapA", temporary);
    registry.SetEnabled(preview, false);
    const auto before_preview = EncodeSceneLayout(*store.Current("mapA"));
    controller.Capture(true);
    io->Pump();
    controller.Advance(mapA);
    Check(EncodeSceneLayout(*store.Current("mapA")) == before_preview, "session preview changed saved layout");
    controller.Execute({LayoutOperation::Load, "first"}, "mapA", 11);
    io->Pump();
    controller.Advance(mapB);
    for (unsigned i = 0; i < 6; ++i)
        tick(mapB);
    auto with_preview = ids;
    with_preview.push_back(preview);
    Check(registry.Ids() == with_preview, "noncurrent map replacement committed in wrong world");
    for (unsigned i = 0; i < 32; ++i)
        tick(mapA);
    Check(registry.Ids().size() == 3 && registry.Contains(preview) && removed == 2,
          "layout replacement affected session preview");
    const auto replacement = registry.Ids();
    for (auto id : replacement)
        registry.Delete(id);
    tick(mapA);
    tick(mapA);
    Check(store.Current("mapA")->characters.empty(), "all-deleted layout was not saved as empty");
    Check(store.Named("mapA", "first").characters.size() == 2, "deletion modified a named snapshot");
    CharacterPlan closing_plan;
    closing_plan.package.npc_id = 77;
    closing_plan.source_intent = BrowseNpc{77};
    registry.Add("mapB", closing_plan, {}, a.placement);
    // Worker observes stop BEFORE the final official capture. Pumping an
    // empty queue must not let it exit; Close submits and seals on that frame.
    Check(!detail::PumpStoppingLayouts(api::RuntimeHostPhase::Stopping, *io), "writer exited before final frame");
    Check(!io->Status().sealed, "worker sealed a still-running producer");
    controller.Close();
    registry.Shutdown();
    Check(io->Status().sealed && !io->Status().Drained(), "last capture not retained before seal");
    Check(!detail::PumpStoppingLayouts(api::RuntimeHostPhase::Stopping, *io),
          "writer claimed client closed during drain");
    Check(detail::PumpStoppingLayouts(api::RuntimeHostPhase::Stopped, *io),
          "writer did not finish after client closure");
    Check(store.Current("mapB")->characters.size() == 1 && store.Current("mapB")->characters[0].enabled,
          "host shutdown was persisted as user disable");

    // A new controller/registry is a new process: deleted actors stay deleted.
    CatalogBrowser fresh_catalog(readers);
    SceneCharacters fresh(runtime.Sessions(), SceneCharacters::Create{});
    auto fresh_io = std::make_shared<LayoutIo>(folder);
    LayoutController fresh_control(fresh, fresh_catalog, fresh_io);
    fresh_control.Advance(mapA);
    fresh_io->Pump();
    fresh_control.Advance(mapA);
    fresh_control.Capture(true);
    fresh_io->Pump();
    Check(fresh.Ids().empty() && fresh_control.Snapshot().maps.at("mapA").initialized,
          "empty map restored stale actors");
    fresh_control.Close();
    fresh.Shutdown();

    // Corrupt input remains untouched until the user explicitly keeps current.
    std::filesystem::create_directories(folder / "map-corrupt");
    {
        std::ofstream f(folder / "map-corrupt" / "current.json");
        f << "broken";
    }
    CatalogBrowser broken_catalog(readers);
    SceneCharacters broken(runtime.Sessions(), SceneCharacters::Create{});
    auto broken_io = std::make_shared<LayoutIo>(folder);
    LayoutController broken_control(broken, broken_catalog, broken_io);
    broken_control.Advance(SceneAddress{"corrupt", 3});
    broken_io->Pump();
    broken_control.Advance(SceneAddress{"corrupt", 3});
    broken_control.Capture(true);
    broken_io->Pump();
    Check(!broken_control.Snapshot().maps.at("corrupt").initialized, "corrupt input treated as empty map");
    {
        std::ifstream f(folder / "map-corrupt" / "current.json");
        std::string text;
        f >> text;
        Check(text == "broken", "corrupt original silently overwritten");
    }
    broken_control.Execute({LayoutOperation::Save, "invalid/name"}, "corrupt", 11);
    broken_io->Pump();
    broken_control.Advance(SceneAddress{"corrupt", 3});
    Check(!broken_control.Snapshot().maps.at("corrupt").initialized,
          "a failed explicit save accepted the working map");
    broken_control.Execute({LayoutOperation::Save, "accepted-current"}, "corrupt", 12);
    broken_io->Pump();
    broken_control.Advance(SceneAddress{"corrupt", 3});
    Check(broken_control.Snapshot().maps.at("corrupt").initialized,
          "successful explicit save did not accept the current working arrangement");
    CharacterPlan after_failure;
    after_failure.package.npc_id = 77;
    after_failure.source_intent = BrowseNpc{77};
    const auto recovered_id = broken.Add("corrupt", after_failure, {}, a.placement);
    broken.SetEnabled(recovered_id, false);
    broken_control.Capture(true);
    broken_io->Pump();
    broken_control.Advance(SceneAddress{"corrupt", 3});
    Check(store.Current("corrupt")->characters.size() == 1,
          "automatic saves remained disabled after a successful explicit save");
    Check(store.Named("corrupt", "accepted-current").characters.empty(),
          "later automatic save changed the explicit snapshot");
    broken.Delete(recovered_id);
    broken.Service({}, SceneAddress{"corrupt", 3}, runtime.Appearance(), {});
    broken_control.Capture(true);
    broken_io->Pump();
    // Keeping an already accepted map is not another initialization step.
    broken_control.Execute({LayoutOperation::RetryCurrent}, "corrupt", 13);
    std::filesystem::create_directories(folder / "map-keep-corrupt");
    {
        std::ofstream f(folder / "map-keep-corrupt" / "current.json");
        f << "broken";
    }
    const SceneAddress keep_corrupt{"keep-corrupt", 4};
    broken_control.Advance(keep_corrupt);
    broken_io->Pump();
    broken_control.Advance(keep_corrupt);
    Check(!broken_control.Snapshot().maps.at("keep-corrupt").initialized,
          "corrupt keep-current fixture was silently adopted");
    broken_control.Execute({LayoutOperation::KeepCurrent}, "keep-corrupt", 14);
    broken_io->Pump();
    Check(store.Current("keep-corrupt")->characters.empty(), "explicit keep current failed");
    broken_io->Pump();
    Check(store.Current("corrupt")->characters.empty(), "explicit keep current failed");
    broken_control.Close();
    broken.Shutdown();

    // Background automatic writes coalesce, explicit snapshots keep their value.
    auto queue = std::make_shared<LayoutIo>(folder);
    auto one = std::make_shared<SceneLayout>(saved);
    const auto w = queue->Submit({LayoutIoKind::WriteCurrent, "mapA", {}, one, false, 1});
    auto two = std::make_shared<SceneLayout>(saved);
    two->characters[0].placement.position.x = 9;
    Check(w == queue->Submit({LayoutIoKind::WriteCurrent, "mapA", {}, two, false, 2}),
          "automatic writes did not coalesce");
    queue->Submit({LayoutIoKind::Save, "mapA", "captured", one});
    queue->Submit({LayoutIoKind::WriteCurrent, "mapA", {}, one, false, 3});
    queue->Pump();
    const auto results = queue->Take();
    Check(results.size() == 3 && results[0].request.revision == 2, "write ordering broken");
    Check(store.Named("mapA", "captured").characters[0].placement.position.x == 1,
          "snapshot did not retain accepted values");
    {
        // An exploration action must not wait for a battle ability batch,
        // including a batch shared with other characters in the layout.
        abilities_ready = false;
        auto exploration = saved;
        exploration.scene = "exploration-only";
        exploration.characters = {b};
        exploration.characters[0].look = {};
        exploration.characters[0].restore.visual_state.reset();
        exploration.characters[0].action = SavedConfiguredAction{ActionDomain::Exploration, "IdleShow"};
        store.SaveCurrent(exploration);
        auto isolated_io = std::make_shared<LayoutIo>(folder);
        CatalogBrowser isolated_catalog(readers);
        SceneCharacters isolated_registry(runtime.Sessions(), SceneCharacters::Create{});
        LayoutController isolated(isolated_registry, isolated_catalog, isolated_io);
        const SceneAddress address{exploration.scene, 7};
        for (unsigned i = 0; i < 32; ++i) {
            isolated_io->Pump();
            isolated.Advance(address);
            isolated_catalog.Advance(0);
            isolated_registry.Service({}, address, runtime.Appearance(), {});
        }
        Check(!abilities_ready && isolated_registry.Ids().size() == 1,
              "exploration restore waited for battle discovery");
        const auto& restored = isolated_registry.DesiredAction(isolated_registry.Ids()[0]);
        Check(restored && restored->domain == ActionDomain::Exploration &&
                  std::get<AnimatorState>(restored->request).name == "IdleShow",
              "exploration action was replaced to bypass discovery");
        isolated.Close();
        isolated_registry.Shutdown();
    }
    Check(visual_reads == 0, "ordinary layout restoration read unused reaction data");
    {
        // Authored tasks restore without waiting for unrelated ability discovery.
        abilities_ready = false;
        auto tasks = saved;
        tasks.scene = "task-map";
        tasks.characters[1].action.reset();
        tasks.characters[1].task_catalog = "saved-tasks";
        tasks.characters[1].restore.task_selection = TaskSelection{{"saved-tasks", "continue"}};
        tasks.characters[1].restore.task_selection->visual.targets["Target"] = 90;
        store.SaveCurrent(tasks);
        auto input = std::make_shared<VisualProgramInput>();
        input->tasks = std::make_shared<const TaskCatalog>(ParseLegacyTaskCatalog(R"({
          "format":"hksr.task-catalog","id":"saved-tasks","domain":"battle",
          "visual":{"id":"saved-program","source":"battle/config","scope":"saved","effects":{},
            "contexts":{"phase":{"restore":[]}}},
          "sequences":{"continue":{"entry":{"op":"wait_frame"}}},
          "tasks":{"continue":{"entry":"continue"}}})"));
        input->program = input->tasks->visual;
        auto task_io = std::make_shared<LayoutIo>(folder);
        CatalogBrowser task_catalog(readers);
        SceneCharacters task_registry(runtime.Sessions(), SceneCharacters::Create{});
        task_registry.ConfigurePrograms({{}, {{"saved-tasks", input}}});
        LayoutController task_control(task_registry, task_catalog, task_io);
        const SceneAddress address{tasks.scene, 9};
        for (unsigned i = 0; i < 32; ++i) {
            task_io->Pump();
            task_control.Advance(address);
            task_catalog.Advance(0);
        }
        const auto task_ids = task_registry.Ids();
        Check(!abilities_ready && task_ids.size() == 2, "task layout waited for unrelated ability data");
        const auto selected = task_registry.CaptureTask(task_ids[1]);
        Check(selected && selected->task.name == "continue" && selected->visual.targets.at("Target") == task_ids[0],
              "task selection/target remap missing");
        Check(task_registry.CaptureVisualProgram(task_ids[1])->contexts[0].inputs.targets.at("Target") == task_ids[0],
              "task context target remap missing");
        Check(task_registry.Plan(task_ids[1]).persistence == CharacterPersistence::Layout,
              "restored task became transient");
        task_control.Capture(true);
        task_io->Pump();
        Check(store.Current(tasks.scene)->characters[1].restore.task_selection->task.name == "continue", "restored task was not saved");
        task_registry.PublishTaskCatalogs({});
        task_control.Execute({LayoutOperation::Save, "before-missing"}, tasks.scene, 100);
        task_io->Pump();
        task_control.Advance(address);
        task_control.Execute({LayoutOperation::Load, "before-missing"}, tasks.scene, 101);
        for (unsigned i = 0; i < 32; ++i) {
            task_io->Pump();
            task_control.Advance(address);
            task_catalog.Advance(0);
        }
        Check(task_control.Snapshot().maps.at(tasks.scene).phase == LayoutPhase::Failed && task_registry.Ids() == task_ids &&
                  !task_registry.Status(task_ids[1]).deleting,
              "missing task binding removed old actors");
        task_control.Close();
        task_registry.Shutdown();
    }
    {
        abilities_ready = false;
        auto reaction = saved;
        reaction.scene = "reaction-only";
        reaction.characters = {b};
        reaction.characters[0].look = {};
        reaction.characters[0].restore.visual_state.reset();
        reaction.characters[0].action = VisualActionKey{"battle/config", 28, false};
        store.SaveCurrent(reaction);
        auto reaction_io = std::make_shared<LayoutIo>(folder);
        CatalogBrowser reaction_catalog(readers);
        SceneCharacters reaction_registry(runtime.Sessions(), SceneCharacters::Create{});
        LayoutController reaction_control(reaction_registry, reaction_catalog, reaction_io);
        const SceneAddress address{reaction.scene, 8};
        for (unsigned i = 0; i < 32; ++i) {
            reaction_io->Pump();
            reaction_control.Advance(address);
            reaction_catalog.Advance(0);
            reaction_registry.Service({}, address, runtime.Appearance(), {});
        }
        Check(!abilities_ready && visual_reads == 1 && reaction_registry.Ids().size() == 1,
              "reaction restore blocked on unrelated skills or reread source");
        const auto& restored = reaction_registry.DesiredAction(reaction_registry.Ids()[0]);
        Check(restored && std::get<VisualState>(restored->request).expression.value == "Emo_Stun",
              "saved reaction identity was not resolved");
        reaction_control.Close();
        reaction_registry.Shutdown();
    }
    // Independent-clip characters in Default State must queue default idle on scene entry without
    // leaving Default State, while explicit saved/selected actions keep priority and official actors stay untouched.
    {
        std::map<std::uint64_t, std::uint64_t> queued_at_create;
        SceneCharacters entry_registry(
            runtime.Sessions(),
            [&](CharacterSession& session, const api::WorldFrame&, const SceneCreation& creation) {
                queued_at_create[creation.id] = session.Status().selected_action;
                throw std::runtime_error("stop after observing creation queue");
            });
        api::WorldFrame frame{};
        int dummy_world = 0, dummy_manager = 0;
        frame.world = reinterpret_cast<api::GameWorld*>(&dummy_world);
        frame.manager = {reinterpret_cast<api::EntityManager*>(&dummy_manager), {true, 0}};
        frame.disposing = {false, {true, 0}};
        frame.battle = {false, {true, 0}};
        const SceneAddress address{"entry-idle-scene", 1};

        CharacterPlan default_independent;
        default_independent.package.id = "indep-default";
        default_independent.package.direct_visual.emplace();
        const auto id_default = entry_registry.Add(address.key, default_independent, std::nullopt, CharacterPlacement{});

        CharacterPlan explicit_independent = default_independent;
        explicit_independent.package.id = "indep-explicit";
        const auto id_explicit =
            entry_registry.Add(address.key, explicit_independent,
                               PlacedAction{ActionDomain::Exploration, FreeStyleState{"Talk01"}}, CharacterPlacement{});

        CharacterPlan official_actor;
        official_actor.package.id = "official-default";
        const auto id_official = entry_registry.Add(address.key, official_actor, std::nullopt, CharacterPlacement{});

        for (unsigned i = 0; i < 4; ++i)
            entry_registry.Service(frame, address, runtime.Appearance(), {});

        Check(queued_at_create.at(id_default) == 0 && !entry_registry.DesiredAction(id_default).has_value(),
              "default-state B1 independent character should stay on native controller without queuing an entry clip");
        Check(queued_at_create.at(id_explicit) == 1 && entry_registry.DesiredAction(id_explicit).has_value() &&
                  std::get<FreeStyleState>(entry_registry.DesiredAction(id_explicit)->request).name == "Talk01",
              "explicit action on independent character was not queued");
        Check(queued_at_create.at(id_official) == 0,
              "official actor unexpectedly received entry queue");
        entry_registry.Shutdown();
    }
}
