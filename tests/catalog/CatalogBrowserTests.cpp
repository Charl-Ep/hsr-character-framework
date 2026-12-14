#include <hksr/framework/catalog/CatalogBrowser.hpp>
#include <hksr/framework/catalog/SourceList.hpp>
#include <hksr/framework/character/CharacterPlan.hpp>
#include <stdexcept>
#include <iostream>
#include <type_traits>
#include <utility>
namespace {
namespace api = hksr::api;
using namespace hksr::framework;
template <class T, class = void> struct HasSkin : std::false_type {};
template <class T> struct HasSkin<T, std::void_t<decltype(std::declval<T>().skin)>> : std::true_type {};
static_assert(std::is_same_v<decltype(SourceRequestStatus{}.result), SourceSummary>);
static_assert(!HasSkin<SourceSummary>::value);
void CheckAt(bool condition, int line) {
    if (!condition)
        throw std::runtime_error("catalog browser test failed at line " + std::to_string(line));
}
#define Check(...) CheckAt((__VA_ARGS__), __LINE__)
CharacterPlan PlanOf(const CatalogBrowser& browser, std::uint64_t request,
                     std::shared_ptr<const ModelAssetInput> payload = {}, std::string look = {}) {
    return CharacterPlan::FromPrepared(browser.Prepared(request), std::move(payload), std::move(look));
}
void Finish(CatalogBrowser& browser) {
    for (unsigned i = 0; i != 100; ++i) {
        browser.Advance();
        const auto out = browser.Snapshot();
        bool finished = out->attempted || !out->requested;
        for (const auto& entry : out->sources)
            finished = finished && !entry.second->Pending() &&
                       (entry.second->phase != SourceRequestPhase::Ready || entry.second->actions.finished);
        for (const auto& entry : out->characters)
            finished = finished && entry.second->actions.finished;
        if (finished)
            return;
    }
    throw std::runtime_error("browser test did not finish");
}
struct SlicedRead final : api::AbilitySourceRead {
    int& steps;
    bool cancelled = false;
    int remaining = 3;
    explicit SlicedRead(int& count) : steps(count) {}
    void Advance(std::uint32_t budget) override {
        Check(budget == 2000);
        ++steps;
        if (remaining)
            --remaining;
    }
    void Cancel() override {
        cancelled = true;
    }
    bool Done() const override {
        return !remaining;
    }
    api::AbilitySources Take() override {
        Check(Done());
        return {};
    }
    api::CompletedAbilitySources DrainCompleted() override {
        return {};
    }
};
}
void TestCatalogBrowser() {
    {
        // Language refresh is display-only, sliced, and published atomically.
        auto now = std::chrono::steady_clock::time_point{} + std::chrono::seconds(10);
        std::string language = "zh-cn";
        bool language_missing = false, broken_name = false, switch_on_last = false;
        int language_reads = 0, table_reads = 0, skin_reads = 0;
        std::map<api::CharacterNameKind, unsigned> name_reads;
        CatalogReaders localized;
        localized.characters = [&] {
            ++table_reads;
            api::CharacterCatalog result;
            result.npcs.enumerated = result.players.enumerated = true;
            result.npcs.rows = {{1, "NPC/A", "Model/A", language + " NPC"}};
            api::PlayerCatalogRow player{50, 91, 0, 0, "Player/A", "Player.prefab"};
            player.name = language + " Player";
            player.path_name = language + " Path";
            player.default_skin_name = "Initial";
            result.players.rows.push_back(player);
            player.enhanced = 1;
            result.players.rows.push_back(player);
            return result;
        };
        localized.skins = [&] {
            ++skin_reads;
            return api::CharacterSkinCatalog{{{3, 91, language + " Skin"}}, {}, true};
        };
        localized.text_language = [&]() -> api::TextInput {
            ++language_reads;
            if (language_missing)
                return {false, {}, "temporary language read failure"};
            return {true, language, {}};
        };
        localized.display_name = [&](auto kind, auto id) {
            ++name_reads[kind];
            Check(id == (kind == api::CharacterNameKind::Npc ? 1u : kind == api::CharacterNameKind::Player ? 91u : 3u));
            api::CharacterDisplayName result;
            const char* suffix = kind == api::CharacterNameKind::Npc ? " NPC"
                                 : kind == api::CharacterNameKind::Player ? " Player" : " Skin";
            result.name = {true, language + suffix, {}};
            result.path_name = {true, language + " Path", {}};
            result.default_skin_name = {true, {}, {}}; // Valid empty default skin.
            if (broken_name && kind == api::CharacterNameKind::Player)
                result.name = {false, {}, "one missing name"};
            if (switch_on_last && kind == api::CharacterNameKind::Skin) {
                switch_on_last = false;
                language = "de";
            }
            return result;
        };
        CatalogBrowser names(localized);
        names.Request();
        names.Advance(0, now);
        const auto initial = names.Snapshot();
        Check(initial->text_language == "zh-cn" && initial->rows_revision == 1);
        const auto read_count = language_reads;
        for (int i = 0; i < 10; ++i)
            names.Advance(0, now + std::chrono::milliseconds(i));
        Check(language_reads == read_count && name_reads.empty()); // No per-frame idle read.
        language = "en";
        now += std::chrono::seconds(1);
        names.Advance(0, now); // One NPC read, no partial rows published.
        Check(names.Snapshot()->rows == initial->rows && names.Snapshot()->text_language == "zh-cn");
        names.Advance(0, now);
        names.Advance(0, now);
        Check(names.Snapshot()->rows == initial->rows);
        names.Advance(0, now);
        const auto english = names.Snapshot();
        Check(english->text_language == "en" && english->rows != initial->rows);
        Check(english->rows_revision == initial->rows_revision && table_reads == 1 && skin_reads == 1);
        Check(english->rows->npcs.rows.front().name == "en NPC" && english->skins->rows.front().name == "en Skin");
        Check(english->rows->players.rows[0].name == "en Player" &&
              english->rows->players.rows[1].name == "en Player" &&
              english->rows->players.rows[0].default_skin_name.empty());
        Check(name_reads[api::CharacterNameKind::Player] == 1); // All wrapper variants share an avatar.
        Check(initial->rows->players.rows.front().name == "zh-cn Player"); // Prior snapshots remain immutable.
        // Interrupt an unpublished batch, including a final-item language change.
        language = "fr";
        now += std::chrono::seconds(1);
        names.Advance(0, now);
        language = "ja";
        switch_on_last = true;
        for (int i = 0; i < 3; ++i)
            names.Advance(0, now);
        Check(names.Snapshot()->rows == english->rows);
        for (int i = 0; i < 5; ++i)
            names.Advance(0, now);
        Check(names.Snapshot()->text_language == "de" && names.Snapshot()->rows->npcs.rows.front().name == "de NPC");
        // A missing field preserves only that field; other fields still update.
        broken_name = true;
        language = "ko";
        now += std::chrono::seconds(1);
        for (int i = 0; i < 4; ++i)
            names.Advance(0, now);
        Check(names.Snapshot()->text_language == "ko" && names.Snapshot()->rows->players.rows.front().name == "de Player");
        Check(names.Snapshot()->rows->players.rows.front().path_name == "ko Path" &&
              !names.Snapshot()->localization_error.empty());
        const auto korean = names.Snapshot();
        language_missing = true;
        now += std::chrono::seconds(1);
        names.Advance(0, now);
        Check(names.Snapshot()->rows == korean->rows && names.Snapshot()->text_language == "ko");
        const auto failed_reads = language_reads;
        for (int i = 0; i < 10; ++i)
            names.Advance(0, now);
        Check(language_reads == failed_reads);
        language_missing = false;
        broken_name = false;
        language = "en";
        now += std::chrono::seconds(1);
        names.Advance(0, now);
        // An explicit source refresh cancels obsolete name work; language
        // updates themselves have never re-enumerated the identity tables.
        names.Request(true);
        names.Advance(0, now);
        Check(table_reads == 2 && skin_reads == 2 && names.Snapshot()->rows_revision == 2);
        Check(names.Snapshot()->text_language == "en" && names.Snapshot()->rows->players.rows.front().name == "en Player");
        Check(names.Snapshot()->localization_error.empty());
        // New source preparation must make progress while names are refreshing.
        language = "zh-cn";
        now += std::chrono::seconds(1);
        names.Advance(0, now);
        const auto pending = names.Prepare(BrowseNpc{1});
        names.Advance(0, now);
        Check(names.Snapshot()->Source(pending)->phase == SourceRequestPhase::Ready);
        Check(names.Snapshot()->text_language == "en"); // Name batch still pending.
        const auto plan = PlanOf(names, pending);
        for (int i = 0; i < 12; ++i)
            names.Advance(0, now);
        Check(names.Snapshot()->text_language == "zh-cn" && PlanOf(names, pending).package.id == plan.package.id);
        Check(table_reads == 2 && skin_reads == 2);
        // Missing language after collecting a partial batch pauses only names.
        language = "en";
        now += std::chrono::seconds(1);
        names.Advance(0, now);
        language_missing = true;
        names.Advance(0, now);
        const auto stalled_reads = language_reads;
        for (int i = 0; i < 5; ++i)
            names.Advance(0, now);
        Check(language_reads == stalled_reads && names.Snapshot()->text_language == "zh-cn");
        language_missing = false;
        now += std::chrono::seconds(1);
        for (int i = 0; i < 6; ++i)
            names.Advance(0, now);
        Check(names.Snapshot()->text_language == "en" && names.Snapshot()->localization_error.empty());
    }
    {
        CatalogReaders skin_readers;
        int prepares = 0;
        skin_readers.characters = [] { return api::CharacterCatalog{}; };
        skin_readers.skins = [] {
            api::CharacterSkinCatalog out;
            out.complete = true;
            out.rows = {{1100101, 1001, "Skin"}};
            return out;
        };
        skin_readers.prepare_skin = [&](std::uint32_t id) -> std::shared_ptr<api::CharacterSkin> {
            Check(id == 1100101);
            ++prepares;
            return {};
        };
        CatalogBrowser skins(std::move(skin_readers));
        const auto request = skins.Prepare(BrowseSkin{1100101});
        Finish(skins);
        Check(skins.Snapshot()->skins->complete && skins.Snapshot()->skins->rows.front().skin_id == 1100101);
        const auto source = skins.Snapshot()->Source(request);
        Check(source->phase == SourceRequestPhase::Failed && std::get<BrowseSkin>(source->input).skin_id == 1100101 &&
              prepares == 1);
        Check(!source->result.character); // never falls back to DevSkinID or an NPC
    }
    {
        auto make_monster = [](std::uint32_t id, std::uint32_t group_id, api::MonsterRank rank,
                               std::int32_t atlas_sort, std::uint32_t camp_id, std::string camp_name,
                               std::string config, std::string prefab, std::string name) {
            api::MonsterCatalogRow r;
            r.id = id;
            r.group_id = group_id;
            r.camp_id = camp_id;
            r.atlas_sort = atlas_sort;
            r.rank = rank;
            r.name = std::move(name);
            r.camp_name = std::move(camp_name);
            r.character_config = std::move(config);
            r.prefab = std::move(prefab);
            return r;
        };
        std::vector<api::MonsterCatalogRow> monster_rows = {
            make_monster(1001010, 1001010, api::MonsterRank::Minion, 50, 1, "Camp", "Monster/Minion.json", "Monster/Minion.prefab", "Soldier"),
            make_monster(1001011, 1001010, api::MonsterRank::Minion, 51, 1, "Camp", "Monster/Minion2.json", "Monster/Minion.prefab", "Soldier Variant"),
            make_monster(1004010, 1004010, api::MonsterRank::BigBoss, 10, 2, "BossCamp", "Monster/Boss.json", "Monster/Boss.prefab", "Phantylia"),
            make_monster(1003010, 1003010, api::MonsterRank::LittleBoss, 20, 2, "BossCamp", "Monster/LittleBoss.json", "Monster/LittleBoss.prefab", "Kafka"),
            make_monster(1002010, 1002010, api::MonsterRank::Elite, 30, 1, "Camp", "Monster/Elite.json", "Monster/Elite.prefab", "Automaton"),
            make_monster(9000010, 9000010, api::MonsterRank::BigBoss, 0, 2, "Activity", "Monster/Activity.json", "Monster/Activity.prefab", "Activity Boss"),
        };
        const auto all = CanonicalMonsterIndices(monster_rows, "", MonsterRankFilter::All);
        Check(all.size() == 4);
        Check(monster_rows[all[0]].id == 1004010); // BigBoss first
        Check(monster_rows[all[1]].id == 1003010); // LittleBoss second
        Check(monster_rows[all[2]].id == 1002010); // Elite third
        Check(monster_rows[all[3]].id == 1001010); // Canonical Minion (group_id == id) fourth; activity excluded
        const auto bosses = CanonicalMonsterIndices(monster_rows, "", MonsterRankFilter::Boss);
        Check(bosses.size() == 2 && monster_rows[bosses[0]].id == 1004010 && monster_rows[bosses[1]].id == 1003010);
        const auto elites = CanonicalMonsterIndices(monster_rows, "", MonsterRankFilter::Elite);
        Check(elites.size() == 1 && monster_rows[elites[0]].id == 1002010);
        const auto regulars = CanonicalMonsterIndices(monster_rows, "", MonsterRankFilter::Regular);
        Check(regulars.size() == 1 && monster_rows[regulars[0]].id == 1001010);

        CatalogReaders monster_readers;
        monster_readers.characters = [&] {
            api::CharacterCatalog out;
            out.npcs.enumerated = out.players.enumerated = out.avatars.enumerated = out.monsters.enumerated = true;
            out.monsters.rows = monster_rows;
            return out;
        };
        monster_readers.document = [](api::ActionConfigKind kind, const std::string& path) {
            api::ActionConfigInput out;
            out.kind = kind;
            out.path = path;
            out.loaded = true;
            out.presentation = {path, {true, "StandBy", {}}, {true, {}, {}}, {true, {}, {}}};
            return out;
        };
        CatalogBrowser browser(std::move(monster_readers));
        const auto req = browser.Prepare(BrowseMonster{1004010});
        Finish(browser);
        const auto source = browser.Snapshot()->Source(req);
        Check(source && source->phase == SourceRequestPhase::Ready && source->result.character &&
              source->result.character->construction == ConstructionKind::BattleActor &&
              source->result.character->monster_id == 1004010 &&
              source->result.presentation && source->result.presentation->model.model_path == "Monster/Boss.prefab");
        const auto plan = CharacterPlan::FromPrepared(browser.Prepared(req));
        Check(plan.package.construction == ConstructionKind::BattleActor && plan.alternate &&
              plan.action_sources.size() == 1 && plan.action_sources.front().domain == ActionDomain::Battle);
    }
    api::CharacterCatalog rows;
    rows.npcs.enumerated = rows.players.enumerated = rows.avatars.enumerated = true;
    rows.npcs.rows = {{91, "Npc/A", "Model/A"}};
    rows.players.rows = {{11, 91, 0, 0, "Player/A", "Player.prefab"}, {11, 91, 0, 1, "Player/Skin", "Skin.prefab"}};
    rows.avatars.rows = {{91, "Battle/A", "Battle.prefab"}};
    int table_reads = 0, ability_reads = 0, npc_reads = 0, ready_reads = 0, pose_visual_reads = 0;
    std::map<std::string, int> document_reads;
    bool broken_battle = false, broken_tables = false;
    CatalogReaders readers{[&] {
                               ++table_reads;
                               if (broken_tables)
                                   throw std::runtime_error("table fail");
                               return rows;
                           },
                           [&](auto kind, const std::string& path) {
                               ++document_reads[path];
                               if (broken_battle && path == "Battle/A")
                                   throw std::runtime_error("battle fail");
                               api::ActionConfigInput out;
                               out.path = path;
                               out.kind = kind;
                               out.loaded = true;
                               out.presentation = {
                                   path, {true, "StandBy", {}}, {true, {"Event/Shared"}, {}}, {true, {}, {}}};
                               out.states = {{path == "Battle/A" ? "SkillReady" : "StandBy", "declared field"}};
                               if (kind == api::ActionConfigKind::Battle) {
                                   api::SkillInput skill;
                                   skill.source_index = 0;
                                   skill.ready_state = {true, "SkillReady", {}};
                                   out.skills.rows.push_back(skill);
                               }
                               if (kind == api::ActionConfigKind::AnimationEvent) {
                                   out.referenced_event_file = {true, path, {}}; // cycle must stop
                                   out.abilities = {{"ability/A", "task"}};
                               }
                               return out;
                           },
                           [&](const auto& keys) {
                               ++ability_reads;
                               api::AbilitySources out;
                               for (const auto& key : keys) {
                                   api::AnimationTaskSource source;
                                   source.ability = key;
                                   source.state = {true, "Attack", {}};
                                   out.animations.push_back(source);
                               }
                               return out;
                           },
                           [&](void* component) {
                               Check(component == reinterpret_cast<void*>(123));
                               ++npc_reads;
                               api::NpcMotionSources out;
                               api::NpcMotionRow row;
                               row.id = 42;
                               out.motions.push_back(row);
                               return out;
                           }};
    readers.ready_defaults = [&] {
        ++ready_reads;
        api::ReadyAnimationDefaults defaults;
        defaults.default_expression = {true, "FaceDefault", {}};
        defaults.hit_additive_layer = {true, "HitAdditive", {}};
        defaults.hit_override_layer = {true, "HitOverride", {}};
        defaults.empty_layer_state = {true, "Empty", {}};
        defaults.transition_in = {true, 0.17f, {}};
        api::ReadyTransitionInput edge;
        edge.from = {true, 1, {}};
        edge.to = {true, 2, {}};
        edge.state = {true, "DefaultReadyEdge", {}};
        defaults.transitions.push_back(edge);
        return defaults;
    };
    readers.visuals = [&](const auto& source) {
        ++pose_visual_reads;
        api::VisualConfigSources out;
        out.character_config = source;
        out.context_available = true;
        out.defaults.loaded = true;
        out.defaults.behaviors.enumerated = true;
        out.defaults.source = "Shared";
        api::VisualBehaviorInput row;
        row.flag = {true, 99, {}};
        row.emotion = {true, "Emo_Hit", {}};
        row.recover.resolved_state = {true, "Recover", {}};
        out.defaults.behaviors.rows.push_back(row);
        return out;
    };
    int hit_config_reads = 0, hit_weight_reads = 0, hit_name_reads = 0;
    readers.hit_character = [&](const auto& path) {
        ++hit_config_reads;
        api::CharacterHitInput out;
        out.source = path;
        out.loaded = true;
        return out;
    };
    readers.hit_weights = [&] {
        ++hit_weight_reads;
        return api::HitAnimationDefaults{};
    };
    readers.hit_names = [&] {
        ++hit_name_reads;
        return api::VisualReactionInput{};
    };
    // Receiving a hit must not discover the roster, actions, events or abilities.
    {
        CatalogBrowser receiving(readers);
        Check(!receiving.ResolveHitInputs("Battle/A", false));
        receiving.Advance(100000);
        const auto input = receiving.ResolveHitInputs("Battle/A", false);
        Check(input && input->character->source == "Battle/A" && !input->visuals);
        Check(table_reads == 0 && document_reads.empty() && ability_reads == 0 && pose_visual_reads == 0);
        Check(hit_config_reads == 1 && hit_name_reads == 1 && hit_weight_reads == 1 && ready_reads == 1);
        Check(receiving.ResolveHitInputs("Battle/A", false).has_value());
        Check(!receiving.ResolveHitInputs("Battle/B", true));
        receiving.Advance(100000);
        Check(receiving.ResolveHitInputs("Battle/B", true)->visuals->character_config == "Battle/B");
        Check(hit_config_reads == 2 && hit_weight_reads == 1 && ready_reads == 1 && pose_visual_reads == 1);
        Check(document_reads.empty() && ability_reads == 0 && table_reads == 0);
        const auto old = receiving.ResolveHitInputs("Battle/A", false);
        receiving.RefreshDocument({api::ActionConfigKind::Battle, "Battle/A"});
        Check(!receiving.ResolveHitInputs("Battle/A", false));
        receiving.Advance(100000);
        Check(receiving.ResolveHitInputs("Battle/A", false)->character != old->character && old->character->loaded);
    }
    hit_config_reads = hit_weight_reads = hit_name_reads = ready_reads = pose_visual_reads = 0;
    CatalogBrowser browser(readers);
    Check(table_reads == 0 && ready_reads == 0 && !browser.Snapshot()->requested);
    auto selection = browser.Prepare(BrowsePlayer{{11, 0, 1}});
    Check(table_reads == 0);
    Finish(browser);
    auto view = browser.Snapshot();
    Check(std::get<BrowsePlayer>(view->Source(selection)->input).key.skin == 1);
    Check(table_reads == 1 &&
          view->Source(selection)->result.character->appearance->template_prefab == "Skin.prefab");
    Check(PlanOf(browser, selection).package.npc_id == 0 &&
          PlanOf(browser, selection).package.construction == ConstructionKind::StoryActor);
    Check(document_reads["Battle/A"] == 1 && document_reads["Event/Shared"] == 1 && ability_reads == 1);
    Check(view->Source(selection)->actions.proposals.size() >= 4 && PlanOf(browser, selection).alternate);
    // Exercise the production CatalogReaders -> Browser -> ActionCatalog ->
    // immutable request path, not defaults injected directly into playback.
    Check(ready_reads == 1 && view->Source(selection)->actions.ready_actions.size() == 1);
    const auto& defaults = view->Source(selection)->actions.ready_actions.front()->defaults;
    Check(defaults.default_expression.available && defaults.default_expression.value == "FaceDefault");
    Check(defaults.hit_additive_layer.value == "HitAdditive" && defaults.hit_override_layer.value == "HitOverride");
    Check(defaults.empty_layer_state.value == "Empty" && defaults.transition_in.value == 0.17f);
    Check(defaults.transitions.size() == 1 && defaults.transitions.front().state.value == "DefaultReadyEdge");
    const auto roots = PlanOf(browser, selection).action_sources;
    const auto ready_pose = browser.ResolvePose(roots, ReadyPoseSelection{"Battle/A", 0, -1});
    Check(ready_pose && std::get<ReadyState>(*ready_pose).actions->defaults.transition_in.value == 0.17f);
    Check(document_reads["Battle/A"] == 1 && ready_reads == 1); // resolver uses the shared cache
    bool foreign_pose = false, missing_pose = false;
    try {
        browser.ResolvePose(roots, ReadyPoseSelection{"Battle/Other", 0, -1});
    } catch (const std::invalid_argument&) {
        foreign_pose = true;
    }
    try {
        browser.ResolvePose(roots, ReadyPoseSelection{"Battle/A", 44, -1});
    } catch (const std::runtime_error&) {
        missing_pose = true;
    }
    Check(foreign_pose && missing_pose && document_reads.count("Battle/Other") == 0);
    Check(!browser.ResolvePose(roots, ReactionSelection{"Battle/A", 99, true}) && pose_visual_reads == 0);
    Finish(browser);
    const auto recovery_pose = browser.ResolvePose(roots, ReactionSelection{"Battle/A", 99, true});
    Check(recovery_pose && std::get<VisualState>(*recovery_pose).recover &&
          std::get<VisualState>(*recovery_pose).expression.value == "Emo_Hit");
    Check(pose_visual_reads == 1 && document_reads["Battle/A"] == 1);
    const auto immutable = view;
    const auto current = browser.Prepare(BrowseNpc{91});
    Check(PlanOf(browser, selection).package.appearance.has_value()); // another client cannot invalidate it
    Finish(browser);
    Check(PlanOf(browser, current).package.npc_id == 91 && !PlanOf(browser, current).package.appearance);
    Check(std::get<BrowseNpc>(browser.Snapshot()->Source(current)->input).id == 91u);
    Check(immutable->sources.size() == 1 && immutable->Source(selection)->result.character->appearance.has_value());
    browser.Prepare(BrowsePlayer{{11, 0, 1}});
    Finish(browser);
    Check(document_reads["Battle/A"] == 1 && table_reads == 1);
    Check(ready_reads == 1); // shared defaults are not reread for each selection
    browser.RefreshAbility("ability/A");
    Finish(browser);
    Check(ability_reads == 2 && document_reads["Event/Shared"] == 1);
    browser.RefreshDocument({api::ActionConfigKind::AnimationEvent, "Event/Shared"});
    Finish(browser);
    Check(document_reads["Event/Shared"] == 2 && document_reads["Battle/A"] == 1);
    Check(browser.NpcMotions(reinterpret_cast<void*>(123)).motions[0].id == 42 && npc_reads == 1);
    const auto missing = browser.Prepare(BrowsePlayer{{11, 0, 9}});
    Finish(browser);
    Check(!browser.Snapshot()->Source(missing)->result.character);
    Check(browser.Snapshot()->Source(missing)->phase == SourceRequestPhase::Unresolved);
    const auto bad = browser.Prepare(BrowseNpc{404});
    Finish(browser);
    Check(!browser.Snapshot()->Source(bad)->error.empty());
    const auto good = browser.Prepare(BrowseNpc{91});
    Finish(browser);
    Check(browser.Snapshot()->Source(good)->error.empty());
    // Independent battle failure leaves a usable exploration plan and no
    // automatic retry. Explicit retry reuses successful table reads.
    broken_battle = true;
    CatalogBrowser partial(readers);
    selection = partial.Prepare(BrowsePlayer{{11, 0, 0}});
    Finish(partial);
    Check(PlanOf(partial, selection).package.appearance && !PlanOf(partial, selection).alternate);
    const auto original_source = partial.Snapshot()->sources.at(selection);
    const auto original_plan = PlanOf(partial, selection);
    auto reads = document_reads["Battle/A"];
    partial.Advance();
    Check(document_reads["Battle/A"] == reads);
    broken_battle = false;
    const auto retry = partial.RetrySource(selection);
    Finish(partial);
    Check(PlanOf(partial, retry).alternate.has_value() && document_reads["Battle/A"] == reads + 1);
    Check(!PlanOf(partial, selection).alternate); // old result is not silently rewritten
    Check(!original_plan.alternate && !original_source->result.presentation &&
          original_source->phase == SourceRequestPhase::Ready);
    // Table failure is not a dependency of an author's explicit NPC package.
    broken_tables = true;
    CatalogBrowser authored(readers);
    CharacterPackage package;
    package.id = "authored";
    package.npc_id = 123;
    selection = authored.Prepare(package);
    Finish(authored);
    Check(PlanOf(authored, selection).package.npc_id == 123 && !authored.Snapshot()->table_error.empty());
    broken_tables = false;
    authored.Request(true);
    Finish(authored);
    Check(authored.Snapshot()->table_error.empty());
    {
        auto external = package;
        external.source = SourceKind::External;
        external.appearance = Appearance{"External.prefab", "assets", "External/config", "External/config"};
        const auto request = authored.Prepare(external);
        Finish(authored);
        const auto published = authored.Snapshot();
        auto payload = std::make_shared<ModelAssetInput>();
        std::weak_ptr<const ModelAssetInput> retained = payload;
        auto copy = PlanOf(authored, request, payload);
        payload.reset();
        authored.Request(true);
        Finish(authored);
        Check(PlanOf(authored, request).package.id == external.id && !retained.expired());
        authored.ReleaseSource(request);
        bool released = false;
        try {
            PlanOf(authored, request);
        } catch (const std::invalid_argument&) {
            released = true;
        }
        Check(released && !authored.Snapshot()->Source(request) &&
              published->Source(request)->result.character->id == external.id);
        Check(!retained.expired() && copy.package.source == SourceKind::External);
        copy.payload.reset();
        Check(retained.expired());
    }
    browser.InspectActions(27, {{ActionDomain::Battle, {api::ActionConfigKind::Battle, "Battle/A"}}});
    Finish(browser);
    browser.Prepare(BrowseNpc{91});
    Finish(browser);
    Check(browser.Snapshot()->Actions(27)->actions.proposals.front().domain == ActionDomain::Battle);
    // Repeated NPC resources do not constrain an independent Player source.
    rows.npcs.rows = {{91, "Npc/A", "Entity/Standard"}, {92, "Npc/A", "Entity/Other"}};
    rows.players.rows = {{1202, 1202, 0, 0, "Player/A", "Player.prefab"}};
    CatalogBrowser variants(readers);
    const auto independent = variants.Prepare(BrowsePlayer{{1202, 0, 0}});
    Finish(variants);
    Check(variants.Snapshot()->Source(independent)->phase == SourceRequestPhase::Ready);
    Check(PlanOf(variants, independent).package.npc_id == 0 &&
          PlanOf(variants, independent).package.construction == ConstructionKind::StoryActor &&
          PlanOf(variants, independent).package.appearance->template_prefab == "Player.prefab");
    rows.npcs.rows.clear();
    variants.Request(true);
    const auto without_npcs = variants.Prepare(BrowsePlayer{{1202, 0, 0}});
    Finish(variants);
    Check(PlanOf(variants, without_npcs).package.npc_id == 0 &&
          PlanOf(variants, without_npcs).package.appearance->template_prefab == "Player.prefab");
    auto unavailable_readers = readers;
    unavailable_readers.ready_defaults = []() -> api::ReadyAnimationDefaults {
        throw std::runtime_error("defaults read failed");
    };
    CatalogBrowser unavailable(unavailable_readers);
    unavailable.Request();
    unavailable.Advance();
    unavailable.InspectActions(27, {{ActionDomain::Battle, {api::ActionConfigKind::Battle, "Battle/A"}}});
    Finish(unavailable);
    Check(unavailable.Snapshot()->Actions(27)->actions.ready_actions.size() == 1);
    Check(!unavailable.Snapshot()->Actions(27)->actions.ready_actions.front()->defaults.default_expression.available);
    Check(unavailable.Snapshot()->Actions(27)->actions.ready_actions.front()->defaults.transition_in.error ==
          "defaults read failed");
    int sliced_steps = 0, sliced_begins = 0;
    auto incremental = readers;
    incremental.abilities = [](const auto&) -> api::AbilitySources {
        throw std::runtime_error("synchronous reader must not be used");
    };
    incremental.begin_abilities = [&](const auto& names) {
        Check(!names.empty());
        ++sliced_begins;
        return std::make_unique<SlicedRead>(sliced_steps);
    };
    CatalogBrowser slices(incremental);
    const auto sliced = slices.Prepare(BrowsePlayer{{1202, 0, 0}});
    Finish(slices);
    Check(sliced_steps == 3 && sliced_begins == 1 && slices.Snapshot()->Source(sliced)->actions.finished);
    slices.RefreshAbility("ability/A");
    slices.Advance(0);
    Check(sliced_steps == 4);
    Check(!slices.CancelPending());
    Check(slices.CancelPending());
    Check(sliced_steps == 6);
    // No source-window selection or table query is needed to discover two
    // saved actors. Cache reads are shared, but projected actions are not.
    std::map<std::string, int> shared_reads;
    int shared_abilities = 0;
    CatalogReaders multiple;
    multiple.characters = []() -> api::CharacterCatalog { throw std::runtime_error("table should not be requested"); };
    multiple.document = [&](auto kind, const std::string& path) {
        ++shared_reads[path];
        api::ActionConfigInput out;
        out.kind = kind;
        out.path = path;
        out.loaded = true;
        out.states.push_back({path, "state"});
        if (kind == api::ActionConfigKind::AnimationEvent)
            out.abilities.push_back({"SharedAbility", "ability"});
        else
            out.presentation.event_files = {true, {"SharedEvent"}, {}};
        return out;
    };
    multiple.abilities = [&](const auto& names) {
        ++shared_abilities;
        Check(names == std::vector<std::string>{"SharedAbility"});
        return api::AbilitySources{};
    };
    std::vector<CatalogWork> work_reports;
    CatalogBrowser actors(multiple, [&](const auto& work) { work_reports.push_back(work); });
    const std::vector<ActionSourceRoot> first{{ActionDomain::Battle, {api::ActionConfigKind::Battle, "ActorA"}}};
    const std::vector<ActionSourceRoot> second{
        {ActionDomain::Exploration, {api::ActionConfigKind::Adventure, "ActorB"}}};
    actors.InspectActions(1, first);
    actors.InspectActions(2, second);
    Finish(actors);
    Check(work_reports.size() == 1 && work_reports[0].source_steps == 0 && work_reports[0].action_steps == 4 &&
          work_reports[0].slices > 0 && work_reports[0].max_us <= work_reports[0].total_us);
    auto both = actors.Snapshot();
    const auto rev_a = both->Actions(1)->revision, rev_b = both->Actions(2)->revision;
    Check(!both->requested && both->sources.empty() && shared_reads["SharedEvent"] == 1 && shared_abilities == 1);
    Check(both->Actions(1)->actions.proposals.size() == 2 && both->Actions(2)->actions.proposals.size() == 2);
    const CatalogActionSelection a{rev_a, ConfiguredActionKey{ActionDomain::Battle, "ActorA"}};
    const CatalogActionSelection b{rev_b, ConfiguredActionKey{ActionDomain::Exploration, "ActorB"}};
    Check(std::get<FreeStyleState>(actors.ResolveAction(1, a).request).name == "ActorA");
    Check(std::get<AnimatorState>(actors.ResolveAction(2, b).request).name == "ActorB");
    bool foreign = false;
    try {
        actors.ResolveAction(1, {rev_a, ConfiguredActionKey{ActionDomain::Exploration, "ActorB"}});
    } catch (const std::runtime_error&) {
        foreign = true;
    }
    Check(foreign);
    actors.InspectActions(1, first);
    Check(actors.Snapshot()->Actions(1)->revision == rev_a && shared_reads["ActorA"] == 1);
    actors.RefreshDocument({api::ActionConfigKind::Battle, "ActorA"});
    Check(actors.Snapshot()->characters.at(2) == both->characters.at(2));
    Check(actors.Snapshot()->Actions(2)->revision == rev_b && actors.Snapshot()->Actions(2)->actions.finished);
    Check(std::get<AnimatorState>(actors.ResolveAction(2, b).request).name == "ActorB");
    bool old = false;
    try {
        actors.ResolveAction(1, a);
    } catch (const std::runtime_error&) {
        old = true;
    }
    Check(old);
    Finish(actors);
    Check(shared_reads["ActorA"] == 2 && shared_reads["ActorB"] == 1 && shared_reads["SharedEvent"] == 1);
    Check(actors.Snapshot()->characters.at(2) == both->characters.at(2));
    Check(both->Actions(1)->revision == rev_a && both->Actions(1)->actions.finished); // old snapshot stays immutable
    const auto after_refresh = actors.Snapshot()->Actions(1)->revision;
    actors.RefreshAbility("SharedAbility");
    Finish(actors);
    Check(actors.Snapshot()->Actions(1)->revision != after_refresh &&
          actors.Snapshot()->Actions(2)->revision != rev_b && shared_abilities == 2);
    actors.InspectActions(1, second);
    Finish(actors);
    Check(shared_reads["ActorB"] == 1);
    Check(actors.Snapshot()->Actions(1)->actions.proposals.front().state == "ActorB");
    Check(actors.Snapshot()->Actions(2)->actions.proposals.front().state == "ActorB");
    const auto rejected = actors.Prepare(BrowseNpc{404});
    Finish(actors);
    Check(!actors.Snapshot()->Source(rejected)->error.empty() && actors.Snapshot()->Actions(1)->actions.finished &&
          actors.Snapshot()->Actions(2)->actions.finished);
    Check(shared_reads["ActorB"] == 1); // failing creation preview does not discard actor catalogs
    actors.InspectActions(99, {{ActionDomain::Battle, {api::ActionConfigKind::Battle, "Abandoned"}}});
    actors.ForgetCharacter(99);
    Finish(actors);
    Check(!shared_reads.count("Abandoned") && !actors.Snapshot()->Actions(99));
    // Independent creation requests use one table/config cache, not one
    // mutable selection or a complete reader/cache per caller.
    int concurrent_tables = 0;
    CatalogReaders concurrent;
    concurrent.characters = [&] {
        ++concurrent_tables;
        api::CharacterCatalog data;
        data.npcs.enumerated = data.players.enumerated = data.avatars.enumerated = true;
        data.npcs.rows = {{31, "N31", "M31"}, {32, "N32", "M32"}};
        data.players.rows = {{11, 99, 0, 0, "P11", "P11.prefab"}};
        return data;
    };
    concurrent.document = [](auto kind, const auto& path) {
        api::ActionConfigInput out;
        out.kind = kind;
        out.path = path;
        out.loaded = true;
        return out;
    };
    CatalogBrowser requests(concurrent);
    const auto slow = requests.Prepare(BrowsePlayer{{11, 0, 0}});
    const auto fast = requests.Prepare(BrowseNpc{32});
    const auto fault = requests.Prepare(BrowseNpc{404});
    const auto duplicate = requests.Prepare(BrowsePlayer{{11, 0, 0}});
    const auto abandoned = requests.Prepare(BrowsePlayer{{404, 0, 0}});
    const auto queued = requests.Snapshot();
    requests.ReleaseSource(abandoned);
    requests.ReleaseSource(abandoned);
    Check(queued->Source(abandoned)->phase == SourceRequestPhase::Queued && !requests.Snapshot()->Source(abandoned));
    Check(concurrent_tables == 0);
    bool early = false;
    try {
        PlanOf(requests, slow);
    } catch (const std::runtime_error&) {
        early = true;
    }
    Check(early);
    for (int i = 0; i < 6; ++i)
        requests.Advance();
    Check(requests.Snapshot()->Source(fast)->phase == SourceRequestPhase::Ready &&
          requests.Snapshot()->Source(slow)->phase == SourceRequestPhase::Ready);
    Check(PlanOf(requests, fast).package.npc_id == 32); // no head-of-line block
    Finish(requests);
    Check(PlanOf(requests, slow).package.npc_id == 0 && PlanOf(requests, duplicate).package.npc_id == 0);
    Check(requests.Snapshot()->Source(fault)->phase == SourceRequestPhase::Failed);
    Check(concurrent_tables == 1);
    const auto completed = requests.Snapshot();
    const auto copied_plan = PlanOf(requests, slow);
    requests.Request(true);
    Check(PlanOf(requests, fast).package.npc_id == 32); // table refresh doesn't revoke copied results
    requests.ReleaseSource(slow);
    bool released = false;
    try {
        PlanOf(requests, slow);
    } catch (const std::invalid_argument&) {
        released = true;
    }
    Check(released);
    Check(copied_plan.package.npc_id == 0 && completed->Source(slow)->phase == SourceRequestPhase::Ready);
    Finish(requests);
    Check(concurrent_tables == 2 && PlanOf(requests, duplicate).package.npc_id == 0);
    const auto before_batch = requests.Snapshot();
    std::uint64_t batched = 0;
    requests.BatchSources([&] {
        batched = requests.Prepare(BrowseNpc{31});
        requests.BatchSources([&] { requests.Prepare(BrowseNpc{32}); });
        Check(requests.Snapshot() == before_batch);
    });
    Check(requests.Snapshot() != before_batch && requests.Snapshot()->Source(batched));
    const auto before_throw = requests.Snapshot();
    std::uint64_t interrupted = 0;
    try {
        requests.BatchSources([&] {
            interrupted = requests.Prepare(BrowseNpc{31});
            throw std::runtime_error("fixture");
        });
    } catch (const std::runtime_error&) {
    }
    Check(requests.Snapshot() == before_throw);
    requests.Advance();
    Check(requests.Snapshot()->Source(interrupted)); // no stuck batch after exception
    Finish(requests);
    const auto stable = requests.Snapshot();
    requests.Advance();
    Check(requests.Snapshot() == stable);
    // Source preparation and layout restoration of ordinary actions must not
    // trigger reaction reads. Browsing opts in once per resolved character.
    int visual_reads = 0;
    concurrent.visuals = [&](const std::string& path) {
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
    CatalogBrowser reactions(concurrent);
    const std::vector<ActionSourceRoot> reaction_roots{
        {ActionDomain::Battle, {api::ActionConfigKind::Battle, "Reactions/A"}}};
    reactions.InspectActions(1, reaction_roots);
    Finish(reactions);
    Check(visual_reads == 0);
    Check(reactions.Snapshot()->Actions(1)->actions.finished &&
          reactions.Snapshot()->Actions(1)->actions.visual_states.empty());
    Check(reactions.InspectVisuals(reaction_roots));
    Check(!reactions.Snapshot()->Actions(1)->actions.finished &&
          reactions.Snapshot()->Actions(1)->actions.Ready(ActionDomain::Battle));
    Finish(reactions);
    Check(visual_reads == 1);
    const auto reaction_view = reactions.Snapshot()->Actions(1);
    const auto picked =
        reactions.ResolveAction(1, {reaction_view->revision, VisualActionKey{"Reactions/A", 28, false}});
    Check(std::get<VisualState>(picked.request).expression.value == "Emo_Stun");
    reactions.InspectActions(2, reaction_roots);
    Check(!reactions.InspectVisuals(reaction_roots));
    Finish(reactions);
    Check(visual_reads == 1);
    reactions.RefreshDocument({api::ActionConfigKind::Battle, "Reactions/A"});
    Finish(reactions);
    Check(visual_reads == 2);
    {
        // BrowseNpc resolves Trailblazer official NPCs' outfit Avatar ID end-to-end into CharacterPlan.
        CatalogReaders tb_readers;
        tb_readers.characters = [] {
            api::CharacterCatalog c;
            c.npcs.enumerated = c.players.enumerated = c.avatars.enumerated = true;
            c.npcs.rows = {
                {1990, "Config/ConfigCharacter/NPC/Avatar/NPC_Avatar_Player_Config.json",
                 "Config/ConfigEntity/NPC/Avatar/NPC_Avatar_Lad_PlayerBoy_00_Entity.json"},
                {1991, "Config/ConfigCharacter/NPC/Avatar/NPC_Avatar_PlayerBoy_00_Config.json",
                 "Config/ConfigEntity/NPC/Avatar/NPC_Avatar_Lad_PlayerBoy_00_Entity.json"},
                {1992, "Config/ConfigCharacter/NPC/Avatar/NPC_Avatar_PlayerGirl_00_Config.json",
                 "Config/ConfigEntity/NPC/Avatar/NPC_Avatar_Miss_PlayerGirl_00_Entity.json"},
                {4002, "Config/ConfigCharacter/NPC/Servant/NPC_Servant_PlayerBoyServant_30_Config.json",
                 "Config/ConfigEntity/NPC/Servant/NPC_Servant_PlayerBoyServant_30_Entity.json"},
            };
            c.players.rows = {
                {8001, 8001, 0, 0, "Config/ConfigCharacter/LocalPlayer/LocalPlayer_PlayerBoy_00_Config.json",
                 "Characters/CharacterPrefabs/Player/PlayerBoy_00/Player_Lad_PlayerBoy_00.prefab"},
                {8002, 8002, 0, 0, "Config/ConfigCharacter/LocalPlayer/LocalPlayer_PlayerGirl_00_Config.json",
                 "Characters/CharacterPrefabs/Player/PlayerGirl_00/Player_Miss_PlayerGirl_00.prefab"},
            };
            return c;
        };
        CatalogBrowser tb_browser(tb_readers);
        const auto r1990 = tb_browser.Prepare(BrowseNpc{1990});
        const auto r1991 = tb_browser.Prepare(BrowseNpc{1991});
        const auto r1992 = tb_browser.Prepare(BrowseNpc{1992});
        const auto r4002 = tb_browser.Prepare(BrowseNpc{4002});
        Finish(tb_browser);
        const auto p1990 = PlanOf(tb_browser, r1990);
        const auto p1991 = PlanOf(tb_browser, r1991);
        const auto p1992 = PlanOf(tb_browser, r1992);
        const auto p4002 = PlanOf(tb_browser, r4002);
        Check(p1990.package.npc_id == 1990 && p1990.package.avatar_id == 8001 && !p1990.alternate);
        Check(p1991.package.npc_id == 1991 && p1991.package.avatar_id == 8001 && !p1991.alternate);
        Check(p1992.package.npc_id == 1992 && p1992.package.avatar_id == 8002 && !p1992.alternate);
        Check(p4002.package.npc_id == 4002 && p4002.package.avatar_id == 0 && !p4002.alternate);
    }
    std::cout << "Catalog browser passed: shared reads, per-instance projections, source revision isolation, "
                 "production ready defaults, explicit retries and immutable snapshots; no game.\n";
}
