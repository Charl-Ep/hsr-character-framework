#include "../../tools/DevelopmentControl.hpp"
#include "../../tools/DevelopmentProtocol.hpp"
#include <stdexcept>
#include <thread>

using namespace hksr::framework;
using namespace hksr::research;
namespace {
void CheckAt(bool value, int line) {
    if (!value)
        throw std::runtime_error("development control test failed at line " + std::to_string(line));
}
#define Check(value) CheckAt((value), __LINE__)
} // namespace

void TestDevelopmentControl() {
    using Json = nlohmann::json;
    {
        auto pose = ParseDevelopmentCommand({{"op", "expression_profile"}, {"character", "5"}, {"pose", "smile"}});
        Check(std::get<SelectCharacterExpression>(pose).selection.pose == std::optional<std::string>("smile"));
        pose = ParseDevelopmentCommand({{"op", "expression_profile"}, {"character", 5}, {"pose", nullptr}});
        Check(!std::get<SelectCharacterExpression>(pose).selection.pose);
    }
    {
        unsigned reads = 0;
        DevelopmentControl::Services ports;
        ports.read_npc_action_packages = [&] {
            ++reads;
            return std::make_shared<const NpcActionLibrary>();
        };
        ports.post = [](CharacterCommand command, auto reply) {
            Check(std::holds_alternative<PublishNpcActionPackages>(command));
            CommandReply result;
            result.accepted = true;
            result.npc_action_packages_revision = 7;
            reply(result);
            return 17;
        };
        DevelopmentControl control(42, std::move(ports));
        const auto text = Json{{"format", "hksr.development-commands"},
                               {"process_id", 42},
                               {"request_id", "npc-reload"},
                               {"commands", Json::array({{{"op", "reload_npc_action_packages"}}})}}
                              .dump();
        control.Submit(text);
        bool revision = false;
        for (const auto& line : control.Drain())
            revision = revision || Json::parse(line).value("npc_action_packages_revision", std::string{}) == "7";
        Check(reads == 1 && revision);
        control.Submit(text);
        control.Drain();
        Check(reads == 1);
        const auto command = ParseDevelopmentCommand(
            {{"op", "action"},
             {"character", "5"},
             {"revision", "0"},
             {"action", {{"kind", "npc_package"}, {"package", "demo.npc"}, {"key", "wave"}}}});
        const auto& selection = std::get<NpcMotion>(std::get<SelectCharacterAction>(command).action.request);
        Check(selection.package && selection.package->action_key == "wave" && selection.id == 0);
    }
    {
        unsigned reads = 0, posts = 0;
        bool broken = false;
        std::vector<CharacterCommand> publications;
        DevelopmentControl::Services ports;
        ports.read_task_catalogs = [&] {
            ++reads;
            if (broken)
                throw std::runtime_error("invalid candidate");
            return TaskCatalogInputs{};
        };
        ports.post = [&](CharacterCommand command, auto reply) {
            ++posts;
            publications.push_back(std::move(command));
            CommandReply result;
            result.accepted = true;
            result.task_catalog_revision = posts;
            reply(result);
            return posts;
        };
        DevelopmentControl hot(42, std::move(ports));
        auto request = [](const char* id) {
            return Json{{"format", "hksr.development-commands"},
                        {"process_id", 42},
                        {"request_id", id},
                        {"commands", Json::array({{{"op", "reload_tasks"}}})}}
                .dump();
        };
        hot.Submit(request("one"));
        Check(reads == 1 && posts == 1 && std::holds_alternative<PublishTaskCatalogs>(publications.front()));
        auto output = hot.Drain();
        bool acknowledged = false;
        for (const auto& line : output) {
            const auto row = Json::parse(line);
            if (row.value("task_catalog_revision", std::string{}) == "1")
                acknowledged = true;
        }
        Check(acknowledged);
        hot.Submit(request("one"));
        Check(reads == 1 && posts == 1);
        hot.Drain();
        broken = true;
        hot.Submit(request("bad"));
        Check(reads == 2 && posts == 1);
        Check(Json::parse(hot.Drain().front()).at("event") == "command_error");
        broken = false;
        hot.Submit(request("two"));
        Check(reads == 3 && posts == 2);
    }

    struct Pending {
        CharacterCommand command;
        ApplicationService::ReplySink reply;
    };
    std::vector<Pending> pending;
    ApplicationSnapshot snapshot;
    snapshot.prepared = true;
    snapshot.layouts.available = true;
    snapshot.layouts.maps["map-A"].phase = LayoutPhase::Ready;
    snapshot.layouts.maps["map-A"].operation = LayoutActivity::RestoreCurrent;
    SceneCharacterStatus actor;
    actor.id = 7;
    actor.package.id = "official-player:20:1:0";
    actor.active = true;
    actor.creations = 3;
    actor.placement.position = {1, 2, 3};
    actor.outfit.emplace();
    actor.outfit->avatar = 8005;
    actor.outfit->gender = 1;
    actor.outfit->base_type = 4;
    actor.outfit->applicable = actor.outfit->applied = true;
    actor.action =
        ActionIntentStatus{17, 3, ActionIntentPhase::Returned, ActionOutcome::Returned, "official call returned"};
    snapshot.characters.push_back(actor);
    OperationStatus operation;
    operation.id = 91;
    operation.character = 7;
    operation.kind = OperationKind::Disable;
    operation.phase = OperationPhase::Running;
    snapshot.operations.sequence = 4;
    snapshot.operations.entries.emplace(91, operation);
    operation.id = 92;
    operation.kind = OperationKind::Placement;
    snapshot.operations.entries.emplace(92, operation);
    operation.id = 93;
    operation.kind = OperationKind::Gaze;
    snapshot.operations.entries.emplace(93, operation);

    DevelopmentControl control(42, {[&](auto command, auto reply) {
                                        pending.push_back({std::move(command), std::move(reply)});
                                        return static_cast<std::uint64_t>(pending.size());
                                    },
                                    [&] { return snapshot; }});
    auto drain = [&] {
        std::vector<Json> rows;
        for (const auto& text : control.Drain())
            rows.push_back(Json::parse(text));
        return rows;
    };
    control.Submit("");
    control.Submit(" \t\r\n");
    Check(drain().empty() && pending.empty());
    control.Submit("{");
    const auto malformed = drain();
    Check(malformed.size() == 1 && malformed[0]["event"] == "request_error" && pending.empty());

    Json request = {
        {"format", "hksr.development-commands"},
        {"process_id", 42},
        {"request_id", "first"},
        {"commands", Json::array({{{"op", "browse_actions"}, {"character", "7"}},
                                  {{"op", "state"}, {"character", "7"}, {"domain", "battle"}, {"name", "StandBy"}},
                                  {{"op", "snapshot"}}})}};
    control.Submit(request.dump());
    Check(pending.size() == 2);
    Check(std::get<BrowseCharacterActions>(pending[0].command).id == 7);
    const auto& action = std::get<SelectCharacterAction>(pending[1].command);
    Check(action.id == 7 && action.action.domain == ActionDomain::Battle &&
          std::get<AnimatorState>(action.action.request).name == "StandBy");

    auto rows = drain();
    Check(rows.size() == 3 && rows[0]["event"] == "queued" && rows[0]["serial"] == "1");
    const auto& snap = rows[2]["snapshot"];
    const auto& actor_row = snap["characters"]["7"];
    Check(actor_row["creation"] == "3");
    Check(actor_row["outfit"]["avatar"] == 8005 && actor_row["outfit"]["base_type"] == 4);
    Check(actor_row["playback_rate"] == 1);
    Check(actor_row["package"] == actor.package.id);
    Check(snap["runtime"]["layouts"]["maps"]["map-A"]["phase"] == "ready" &&
          snap["runtime"]["layouts"]["maps"]["map-A"]["operation"] == "restore_current");
    Check(actor_row["action"]["id"] == "17" && actor_row["action"]["phase"] == "returned");
    Check(snap["operations"]["91"]["phase"] == "running");
    Check(snap["operations"]["92"]["kind"] == "placement" && snap["operations"]["93"]["kind"] == "gaze");

    std::thread frame([&] {
        pending[0].reply({1, 7, true, "", 0, 17});
        pending[1].reply({2, 7, false, "missing state", 0});
    });
    frame.join();
    rows = drain();
    Check(rows.size() == 2 && rows[0]["accepted"] == true && rows[1]["error"] == "missing state");
    Check(rows[0]["action_intent"] == "17");

    control.Submit(request.dump());
    Check(pending.size() == 2 && drain()[0]["event"] == "duplicate_ignored");
    request["request_id"] = "wrong-process";
    request["process_id"] = 43;
    control.Submit(request.dump());
    Check(pending.size() == 2 && drain()[0]["event"] == "request_error");
    request["process_id"] = 42;
    request["request_id"] = "independent-errors";
    request["commands"] = Json::array({{{"op", "state"}, {"character", "7"}, {"domain", "wrong"}, {"name", "StandBy"}},
                                       {{"op", "enable"}, {"character", "7"}, {"enabled", false}}});
    control.Submit(request.dump());
    rows = drain();
    Check(rows.size() == 2 && rows[0]["event"] == "command_error" && pending.size() == 3);
    Check(!std::get<EnableCharacter>(pending.back().command).enabled);
    pending.back().reply({3, 7, true, "", 0});
    drain();
    control.Submit("{broken");
    Check(drain()[0]["event"] == "request_error" && pending.size() == 3);

    // Unified HTTP command parsing + strict allowlists + string/int 64-bit IDs
    Check(std::get<BrowsePlayer>(
              std::get<PrepareSource>(
                  ParseDevelopmentCommand({{"op", "prepare_source"}, {"source", {{"kind", "player"}, {"player_id", "1217"}}}}))
                  .source)
              .key.id == 1217);
    Check(std::get<BrowseSkin>(
              std::get<PrepareSource>(
                  ParseDevelopmentCommand({{"op", "prepare_source"}, {"source", {{"kind", "skin"}, {"skin_id", "1100101"}}}}))
                  .source)
              .skin_id == 1100101);
    const auto create = std::get<AddPreparedCharacter>(
        ParseDevelopmentCommand({{"op", "create"}, {"source_request", "12"}, {"near_player", true}}));
    Check(create.source_request == 12 && create.near_player && !create.transient && create.task_catalog.empty());
    const auto preview_creation = std::get<AddPreparedCharacter>(ParseDevelopmentCommand(
        {{"op", "create"}, {"source_request", "12"}, {"task_catalog", "fixture"}, {"transient", true}}));
    Check(preview_creation.transient && preview_creation.task_catalog == "fixture");
    Check(std::get<ReturnToDefaultState>(ParseDevelopmentCommand({{"op", "default_state"}, {"character", "7"}})).id == 7);

    // Unknown field rejected by strict allowlist
    bool rejected_extra = false;
    try {
        ParseDevelopmentCommand({{"op", "enable"}, {"character", "7"}, {"enabled", true}, {"extra_field", 1}});
    } catch (const std::invalid_argument&) {
        rejected_extra = true;
    }
    Check(rejected_extra);

    const auto placed = std::get<AddPreparedCharacter>(
        ParseDevelopmentCommand({{"op", "create"},
                                 {"source_request", "12"},
                                 {"near_player", false},
                                 {"placement",
                                  {{"position", {{"x", 1}, {"y", 2}, {"z", 3}}},
                                   {"rotation", {{"x", 0}, {"y", 0}, {"z", 0}, {"w", 1}}}}}}));
    Check(!placed.near_player && placed.placement.position.z == 3 && placed.placement.rotation.w == 1);
    const auto replace = std::get<ReplacePreparedCharacter>(
        ParseDevelopmentCommand({{"op", "replace_source"}, {"character", "7"}, {"source_request", "12"}}));
    Check(replace.id == 7 && replace.source_request == 12 && !replace.payload);
    Check(std::get<RetrySource>(ParseDevelopmentCommand({{"op", "retry_source"}, {"source_request", "12"}})).request ==
          12);
    Check(std::get<ReleaseSource>(ParseDevelopmentCommand({{"op", "release_source"}, {"source_request", "12"}}))
              .request == 12);

    const auto playback = std::get<SetCharacterPlaybackRate>(
        ParseDevelopmentCommand({{"op", "playback_rate"}, {"character", "7"}, {"rate", 2}}));
    Check(playback.id == 7 && playback.rate == 2);
    for (const auto& rate : {Json(0), Json(3), Json(1.5), Json(-1)}) {
        bool invalid = false;
        try {
            ParseDevelopmentCommand({{"op", "playback_rate"}, {"character", "7"}, {"rate", rate}});
        } catch (const std::invalid_argument&) {
            invalid = true;
        }
        Check(invalid);
    }

    const auto layout = std::get<LayoutCommand>(
        ParseDevelopmentCommand({{"op", "layout"}, {"operation", "load"}, {"name", "test"}, {"scene", "mapA"}}));
    Check(layout.operation == LayoutOperation::Load && layout.name == "test" && layout.scene == "mapA");
    Check(std::get<ReadCharacterControllerActions>(ParseDevelopmentCommand({{"op", "controllers"}, {"character", "7"}}))
              .id == 7);
    Check(std::get<ObserveCharacter>(ParseDevelopmentCommand({{"op", "observe"}, {"character", "7"}})).id == 7);
    Check(std::get<ObserveCharacter>(ParseDevelopmentCommand({{"op", "observe"}, {"character", "0"}})).id == 0);

    const auto free_state = std::get<SelectCharacterAction>(ParseDevelopmentCommand(
        {{"op", "free_state"}, {"character", "7"}, {"domain", "battle"}, {"name", "Skill02_V1"}}));
    Check(free_state.action.domain == ActionDomain::Battle &&
          std::get<FreeStyleState>(free_state.action.request).name == "Skill02_V1");

    const auto visual = std::get<SelectCatalogAction>(ParseDevelopmentCommand(
        {{"op", "action"},
         {"character", "7"},
         {"revision", "9"},
         {"action", {{"kind", "visual_behavior"}, {"source", "battle/config"}, {"flag", 28}, {"recover", true}}}}));
    Check(visual.action.revision == 9 && std::get<VisualActionKey>(visual.action.key).flag == 28 &&
          std::get<VisualActionKey>(visual.action.key).recover);

    const auto program = std::get<SelectCharacterAction>(ParseDevelopmentCommand(
        {{"op", "action"},
         {"character", "7"},
         {"revision", "0"},
         {"action", {{"kind", "program"}, {"program", "fixture"}, {"action", "first"}, {"choices", {{"branch", "a"}}}}}}));
    Check(program.action.domain == ActionDomain::Battle &&
          std::get<ProgramAction>(program.action.request).program == "fixture" &&
          std::get<ProgramAction>(program.action.request).action == "first" &&
          std::get<ProgramAction>(program.action.request).choices.at("branch") == "a");

    Check(std::get<PlaceCharacter>(
              ParseDevelopmentCommand({{"op", "place"},
                                       {"character", "7"},
                                       {"relative", true},
                                       {"placement",
                                        {{"position", {{"x", 1}, {"y", 0}, {"z", 0}}},
                                         {"rotation", {{"x", 0}, {"y", 0}, {"z", 0}, {"w", 1}}}}}}))
              .relative);
    Check(std::get<PlaceCharacter>(
              ParseDevelopmentCommand({{"op", "place"},
                                       {"character", "7"},
                                       {"placement",
                                        {{"snap_to_ground", false},
                                         {"position", {{"x", 0}, {"y", 1}, {"z", 0}}},
                                         {"rotation", {{"x", 0}, {"y", 0}, {"z", 0}, {"w", 1}}}}}}))
              .pose.snap_to_ground == false);

    // Catalog & actions snapshot with unified schema
    auto catalog = std::make_shared<CatalogSnapshot>();
    auto sources = std::make_shared<hksr::api::CharacterCatalog>();
    sources->players.rows.push_back({17, 23, 0, 1, "character.json", "character.prefab"});
    catalog->rows = sources;
    auto preparation = std::make_shared<SourceRequestStatus>();
    preparation->id = 12;
    preparation->phase = SourceRequestPhase::Unresolved;
    preparation->input = BrowsePlayer{{17, 0, 1}};
    preparation->result.finished = true;
    catalog->sources[12] = preparation;
    snapshot.catalog = catalog;
    request["request_id"] = "catalog-snapshot";
    request["commands"] = Json::array({{{"op", "snapshot"}, {"catalog", true}}});
    control.Submit(request.dump());
    rows = drain();
    Check(rows[0]["snapshot"]["catalog"]["players"][0]["player_id"] == "17" &&
          rows[0]["snapshot"]["catalog"]["players"][0]["avatar"] == "23");
    Check(rows[0]["snapshot"]["sources"]["12"]["phase"] == "unresolved");

    auto skin_rows = std::make_shared<hksr::api::CharacterSkinCatalog>();
    skin_rows->complete = true;
    skin_rows->rows.push_back({1100101, 1001, "March"});
    catalog->skins = skin_rows;
    preparation->input = BrowseSkin{1100101};
    request["request_id"] = "skin-snapshot";
    control.Submit(request.dump());
    rows = drain();
    Check(rows[0]["snapshot"]["sources"]["12"]["input"]["skin_id"] == "1100101");
    Check(rows[0]["snapshot"]["catalog"]["skins_complete"] == true &&
          rows[0]["snapshot"]["catalog"]["skins"][0]["avatar_id"] == "1001");

    auto actor_catalog = std::make_shared<CharacterActionCatalog>();
    actor_catalog->revision = 18;
    catalog->characters[7] = actor_catalog;
    ActionProposal proposal;
    proposal.domain = ActionDomain::Battle;
    proposal.state = "AnyState";
    proposal.retirements.push_back({"AnyState", {}});
    actor_catalog->actions.proposals.push_back(proposal);
    auto ready = std::make_shared<ReadyActions>();
    ready->source = "Original/Character.json";
    ReadyPose pose;
    pose.skill_index = 9;
    pose.variant_index = 2;
    pose.state = "UnrelatedPoseName";
    pose.entry_ability = {true, "ActualAbilityKey", {}};
    pose.child_skills = {true, {"ChildKey"}, {}};
    ready->poses.push_back(pose);
    actor_catalog->actions.ready_actions.push_back(ready);

    request["request_id"] = "ready-and-snapshot";
    request["commands"] = Json::array(
        {{{"op", "action"},
          {"character", "7"},
          {"revision", "18"},
          {"action", {{"kind", "ready"}, {"source", ready->source}, {"pose", "0"}}}},
         {{"op", "snapshot"}, {"actions", true}}});
    control.Submit(request.dump());
    rows = drain();
    Check(rows[0]["event"] == "queued");
    const auto& ready_request =
        std::get<ReadyActionKey>(std::get<SelectCatalogAction>(pending.back().command).action.key);
    Check(ready_request.source == ready->source && ready_request.pose == 0);
    const auto& captured = rows[1]["snapshot"]["character_actions"]["7"];
    Check(captured["ready"][0]["state"] == "UnrelatedPoseName");
    Check(captured["configured"][0]["state"] == "AnyState");

    // Visual inputs, signals, and task control
    std::map<std::uint64_t, VisualProgramParameters> overrides;
    std::vector<std::pair<std::uint64_t, VisualProgramSignal>> signals;
    DevelopmentControl preview(
        42, {[&](auto command, auto reply) {
                 pending.push_back({std::move(command), std::move(reply)});
                 return 99;
             },
             [&] { return snapshot; }, [&](auto character, auto inputs) { overrides[character] = std::move(inputs); },
             [&](auto character, auto signal) { signals.emplace_back(character, std::move(signal)); }});
    const auto queued_before = pending.size();
    request["request_id"] = "visual-values";
    request["commands"] = Json::array({{{"op", "visual_inputs"},
                                        {"character", "7"},
                                        {"targets", {{"Target", "9"}}},
                                        {"choices", {{"prize", "grand"}}},
                                        {"anchors", {{"center", {{"position", {6, 0, 58}}}}}}},
                                       {{"op", "visual_inputs"}, {"character", "8"}, {"choices", {{"prize", "minor"}}}}});
    preview.Submit(request.dump());
    Check(preview.Drain().size() == 2 && pending.size() == queued_before && overrides.size() == 2);
    Check(overrides[7].targets.at("Target") == 9 && overrides[8].choices.at("prize") == "minor");
    Check(overrides[7].anchors.at("center").position.z == 58 && overrides[7].anchors.at("center").rotation.w == 1);

    request["request_id"] = "view-events";
    request["commands"] = Json::array(
        {{{"op", "visual_signal"}, {"character", "7"}, {"generation", "11"}, {"intent", "3"}, {"name", "enter_view"}},
         {{"op", "visual_signal"}, {"character", "7"}, {"generation", "0"}, {"intent", "3"}, {"name", "exit_view"}},
         {{"op", "visual_signal"}, {"character", "7"}, {"generation", "11"}, {"intent", "3"}, {"name", "exit_view"}}});
    preview.Submit(request.dump());
    const auto signal_results = preview.Drain();
    Check(signal_results.size() == 3 && signals.size() == 2 && pending.size() == queued_before);
    Check(Json::parse(signal_results[0])["character"] == "7" &&
          Json::parse(signal_results[1])["event"] == "command_error");

    request["request_id"] = "task-control";
    request["commands"] = Json::array({{{"op", "task_select"},
                                        {"character", "7"},
                                        {"creation", "3"},
                                        {"catalog", "test"},
                                        {"task", "attack"},
                                        {"inputs", {{"power", 2}, {"enhanced", true}}}},
                                       {{"op", "task_query"}, {"character", "7"}, {"creation", "3"}},
                                       {{"op", "task_finish"}, {"character", "7"}, {"creation", "3"}},
                                       {{"op", "task_cancel"}, {"character", "7"}, {"creation", "0"}}});
    preview.Submit(request.dump());
    auto task_rows = preview.Drain();
    Check(task_rows.size() == 4 && Json::parse(task_rows.back())["event"] == "command_error");
    const auto& task = std::get<ControlCharacterTask>(pending[pending.size() - 3].command);
    Check(task.id == 7 && task.creation == 3 && task.input.selection->task.name == "attack");
}
