#include <hksr/framework/assets/NpcActionPackage.hpp>
#include <hksr/framework/presentation/playback/NpcActionResolver.hpp>
#include <hksr/framework/character/SceneCharacters.hpp>
#include <hksr/framework/application/CharacterTasks.hpp>
#include <hksr/framework/layout/SceneLayout.hpp>
#include <nlohmann/json.hpp>
#include <chrono>
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace hksr::framework;
using Json = nlohmann::json;
namespace {
void CheckAt(bool value, int line) {
    if (!value) throw std::runtime_error("NPC action package test at line " + std::to_string(line));
}
#define Check(value) CheckAt((value), __LINE__)
template<class F> void Reject(F call) {
    bool rejected = false;
    try { call(); } catch (const std::exception&) { rejected = true; }
    Check(rejected);
}
Json Manifest(const std::string& id = "demo.npc") {
    return {{"format", "hksr.npc-action-package"}, {"schema", 1}, {"id", id}, {"display_name", "Demo"},
        {"provider", "owned-npc-freestyle"}, {"actions", {
            {"wave", {{"indexed_name", "Wave"}, {"expected_body", {{"start_path", "Common/Wave"}, {"loop_path", ""}}}}},
            {"idle", {{"indexed_name", "Idle"}, {"expected_body", {{"start_path", "Common/Idle"}, {"loop_path", ""}}}}}}}};
}
void Write(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << text; out.close(); Check(bool(out));
}
hksr::api::NpcMotionSources Source(unsigned id) {
    hksr::api::NpcMotionSources out;
    out.index.character = "ActualCarrier";
    hksr::api::NpcMotionRow row;
    row.id = id; row.indexed_name = "Wave";
    row.name = {true, "Wave", {}};
    row.source_character = {true, "SharedCharacter", {}};
    row.start_path = {true, "Common/Wave", {}};
    row.loop_path = {true, "", {}};
    out.index.motions.rows.push_back(row); out.motions.push_back(row);
    return out;
}
}
int main(int argc, char** argv) try {
    if (argc == 3 && std::string(argv[1]) == "--directory") {
        const auto library = ReadNpcActionPackages(std::filesystem::u8path(argv[2]));
        Check(library->package_errors.empty() && library->file_errors.empty() && !library->packages.empty());
        for (const auto& [id, package] : library->packages)
            std::cout << id << ": " << package->actions.size() << " logical actions parsed; no game acceptance\n";
        return 0;
    }
    Check(argc == 1);
    const auto manifest = Manifest();
    const auto package = ParseNpcActionPackage(manifest.dump());
    Check(package.actions.size() == 2 && package.actions.at("wave").loop_path.empty() &&
          !package.actions.at("wave").look_at && !package.actions.at("idle").look_at);
    auto authored = manifest;
    authored["default_transition"] = {{"exit", .75}, {"blend", .25}};
    authored["actions"]["wave"]["look_at"] = true;
    authored["actions"]["idle"]["look_at"] = false;
    authored["actions"]["wave"]["events"] = Json::array({
        {{"kind", "effect"}, {"at", .4}, {"asset", "Common/Effect.prefab"}},
        {{"kind", "sound"}, {"at", .1}, {"asset", "Foley"}, {"stop_on_clip_exit", "Wave"},
         {"exit_fade_ms", 500}}
    });
    authored["actions"]["wave"]["ending"] = {
        {"indexed_name", "WaveAS"}, {"expected_body", {{"start_path", "Common/WaveAS"}, {"loop_path", "Common/StandBy"}}}};
    authored["actions"]["wave"]["source_names"] = {{"en", "Cyrene"}, {"zh-CN", "昔涟"}};
    authored["actions"]["wave"]["character_package"] = "actor";
    const auto playback = ParseNpcActionPackage(authored.dump());
    const auto& cues = playback.actions.at("wave").cues;
    Check(playback.default_transition.exit_time == .75 && playback.default_transition.blend_duration == .25);
    Check(playback.actions.at("wave").look_at && playback.actions.at("wave").ending->look_at &&
          !playback.actions.at("idle").look_at);
    authored["actions"]["wave"]["ending"]["look_at"] = false;
    const auto override_ending = ParseNpcActionPackage(authored.dump());
    Check(override_ending.actions.at("wave").look_at && !override_ending.actions.at("wave").ending->look_at);
    authored["actions"]["wave"]["look_at"] = "yes";
    Reject([&] { ParseNpcActionPackage(authored.dump()); });
    authored["actions"]["wave"]["look_at"] = true;
    authored["actions"]["wave"]["ending"]["look_at"] = 1;
    Reject([&] { ParseNpcActionPackage(authored.dump()); });
    authored["actions"]["wave"]["ending"].erase("look_at");
    Check(playback.actions.at("wave").ending->start_path == "Common/WaveAS" &&
          playback.actions.at("wave").source_names.at("zh-CN") == "昔涟" &&
          playback.actions.at("wave").character_package == "actor");
    Check(cues.size() == 2 && cues.front().kind == NpcCueKind::Sound && cues.front().exit_fade_ms == 500 &&
          cues.front().stop_on_clip_exit == "Wave" && cues.back().kind == NpcCueKind::Effect);
    authored["actions"]["wave"]["events"][0]["clip"] = "successor";
    Reject([&] { ParseNpcActionPackage(authored.dump()); });
    auto invalid = manifest;
    invalid["actions"]["wave"]["motion_id"] = 111;
    Reject([&] { ParseNpcActionPackage(invalid.dump()); });
    const auto& wave = package.actions.at("wave");
    for (unsigned id : {111u, 222u, 333u}) Check(ResolveNpcAction(wave, Source(id)) == id);
    auto source = Source(111);
    source.index.motions.rows.push_back(source.index.motions.rows[0]);
    source.index.motions.issues.push_back({9, "other row", "unrelated failure"});
    Check(ResolveNpcAction(wave, source) == 111);
    source.index.motions.rows.back().id = 222;
    Reject([&] { ResolveNpcAction(wave, source); });
    source = Source(111); source.motions[0].loop_path.available = false;
    Reject([&] { ResolveNpcAction(wave, source); });
    source = Source(111); source.motions[0].start_path.value = "Other/Wave";
    Reject([&] { ResolveNpcAction(wave, source); });

    namespace fs = std::filesystem;
    const auto root = fs::canonical(fs::temp_directory_path());
    const auto folder = root / ("hksr-npc-packages-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Check(folder.is_absolute() && folder.parent_path() == root && fs::create_directory(folder));
    struct Cleanup { fs::path path, root; ~Cleanup() {
        if (path.is_absolute() && path.parent_path() == root) { std::error_code e; fs::remove_all(path, e); }
    }} cleanup{folder, root};
    auto listed = manifest;
    listed["actions"]["wave"]["source_names"] = {{"en", "Cyrene"}, {"zh-CN", "昔涟"}};
    listed["actions"]["private"] = listed["actions"]["idle"];
    listed["actions"]["private"]["character_package"] = "private-actor";
    Write(folder / "demo/npc-actions.json", listed.dump());
    Write(folder / "other/npc-actions.json", Manifest("other.npc").dump());
    Write(folder / "bad/npc-actions.json", "{broken");
    auto loaded = ReadNpcActionPackages(folder);
    Check(loaded->packages.size() == 2 && loaded->file_errors.size() == 1);
    Write(folder / "duplicate/npc-actions.json", manifest.dump());
    const auto duplicate = ReadNpcActionPackages(folder);
    Check(duplicate->packages.size() == 1 && duplicate->packages.count("other.npc") &&
          duplicate->package_errors.count("demo.npc"));

    const auto descriptor = Json{{"format", "hksr.character-package"}, {"schema", 2}, {"id", "actor"},
        {"display_name", "Actor"}, {"action_packages", {"demo.npc"}}, {"actions_file", "actions/npc-actions.json"},
        {"source", {{"kind", "official"}, {"npc_id", 77}}}};
    const auto actor = ParseCharacterPackage(descriptor.dump());
    Check(actor.action_packages == std::vector<std::string>{"demo.npc"} &&
          actor.actions_file == "actions/npc-actions.json");
    invalid = descriptor; invalid["actions_file"] = "../escape.json";
    Reject([&] { ParseCharacterPackage(invalid.dump()); });
    invalid = descriptor; invalid["schema"] = 1;
    Reject([&] { ParseCharacterPackage(invalid.dump()); });
    SceneCharacters registry(CharacterSessionServices{}, SceneCharacters::Create{});
    Check(registry.PublishNpcActionPackages(loaded) == 1);
    auto bundled_manifest = Manifest("actor");
    bundled_manifest["actions"] = {
        {"bundled_attack",
         {{"indexed_name", "Wave"}, {"look_at", false}, {"expected_body", {{"start_path", "Common/Wave"}, {"loop_path", ""}}}}}};
    auto bundled = std::make_shared<NpcActionPackage>(ParseNpcActionPackage(bundled_manifest.dump()));
    CharacterPlan plan;
    plan.package = actor; plan.source_intent = BrowseNpc{77};
    plan.local_actions = bundled;
    const auto id = registry.Add("map", plan);
    CharacterPlan plain_plan;
    plain_plan.package = actor;
    plain_plan.package.actions_file.clear();
    plain_plan.source_intent = BrowseNpc{77};
    const auto other_id = registry.Add("other-map", plain_plan);
    Check(registry.Status(id).local_actions_id == "actor" &&
          registry.Status(id).npc_action_library->packages.count("actor") == 1);
    Check(registry.Status(other_id).local_actions_id.empty() &&
          registry.Status(other_id).npc_action_library->packages.count("actor") == 0);
    ApplicationSnapshot snapshot;
    auto status = registry.Status(id); status.active = true;
    snapshot.characters.push_back(status);
    auto motions = std::make_shared<CharacterNpcActions>();
    motions->creation = status.creations; motions->source = Source(111);
    snapshot.npc_actions[id] = motions;
    const auto directory = CharacterTasks(snapshot, id, "zh-CN");
    const auto choice = std::find_if(directory.begin(), directory.end(), [](const auto& entry) {
        const auto* command = std::get_if<SelectCharacterAction>(&entry.command);
        const auto* npc = command ? std::get_if<NpcMotion>(&command->action.request) : nullptr;
        return npc && npc->package && npc->package->action_key == "wave";
    });
    Check(choice != directory.end() && choice->label == "Wave (昔涟)");
    Check(std::none_of(directory.begin(), directory.end(), [](const auto& entry) {
        const auto* command = std::get_if<SelectCharacterAction>(&entry.command);
        const auto* npc = command ? std::get_if<NpcMotion>(&command->action.request) : nullptr;
        return npc && npc->package && npc->package->action_key == "private";
    }));
    registry.Select(id, std::get<SelectCharacterAction>(choice->command).action);
    const auto first = CaptureSceneLayout(registry, "map");
    const auto encoded = EncodeSceneLayout(first);
    Check(encoded.find("npc_package") != std::string::npos && encoded.find("Common/Wave") == std::string::npos);
    const auto restored = DecodeSceneLayout(encoded);
    const auto request = RestoreLayoutAction(restored.characters[0].action, {});
    const auto& logical = std::get<NpcMotion>(request->request);
    Check(logical.id == 0 && logical.package->package_id == "demo.npc" && !logical.definition);
    NpcMotion retired_movement;
    retired_movement.package = NpcPackageSelection{"demo.npc", "girl.run_turnright_l"};
    registry.Add("retired-movement", plan, PlacedAction{ActionDomain::Exploration, retired_movement});
    Check(!CaptureSceneLayout(registry, "retired-movement").characters.front().action);
    NpcMotion different;
    different.package = NpcPackageSelection{"demo.npc", "idle"};
    registry.Select(id, {ActionDomain::Exploration, different});
    Check(!SameLayout(first, CaptureSceneLayout(registry, "map")));
    registry.Select(id, *request);
    Check(SameLayout(first, CaptureSceneLayout(registry, "map")));
    registry.PublishNpcActionPackages(std::make_shared<const NpcActionLibrary>());
    Check(!registry.Status(id).action_package_errors.empty() && !registry.Status(id).transient);
    Check(registry.Status(id).npc_action_library->packages.count("actor") == 1 &&
          registry.Status(other_id).npc_action_library->packages.count("actor") == 0);
    Check(registry.Add("map", plan) != id); // missing actions do not block independent creation
    Reject([&] { registry.CheckNpcPackageSelection(*logical.package); });
    registry.Select(id, {ActionDomain::Exploration, NpcMotion{111}}); // raw operation remains independent

    // Dual-directory built-in + user override + duplicate isolation
    const auto builtin_dir = folder / "builtin";
    const auto user_dir = folder / "user";
    auto builtin_girl = Manifest("official-girl-npc-actions");
    builtin_girl["actions"]["wave"]["display_name"] = "BuiltinWave";
    Write(builtin_dir / "official-girl-npc-actions/npc-actions.json", builtin_girl.dump());
    const auto builtin_only = ReadNpcActionPackages(builtin_dir, user_dir);
    Check(builtin_only->packages.size() == 1 && builtin_only->file_errors.empty() && builtin_only->notices.empty() &&
          builtin_only->packages.at("official-girl-npc-actions")->actions.at("wave").display_name == "BuiltinWave");

    auto user_override = builtin_girl;
    user_override["actions"]["wave"]["display_name"] = "UserWave";
    Write(user_dir / "override/npc-actions.json", user_override.dump());
    Write(user_dir / "extra/npc-actions.json", Manifest("custom.extra").dump());
    const auto merged = ReadNpcActionPackages(builtin_dir, user_dir);
    Check(merged->packages.size() == 2 && merged->file_errors.empty() && merged->notices.size() == 1 &&
          merged->packages.at("official-girl-npc-actions")->actions.at("wave").display_name == "UserWave" &&
          merged->packages.count("custom.extra") == 1);

    // Duplicate user package on a built-in ID keeps the built-in entry and logs a file error
    Write(user_dir / "override-dup/npc-actions.json", user_override.dump());
    const auto dup_user = ReadNpcActionPackages(builtin_dir, user_dir);
    Check(dup_user->packages.count("official-girl-npc-actions") == 1 &&
          dup_user->packages.at("official-girl-npc-actions")->actions.at("wave").display_name == "BuiltinWave" &&
          !dup_user->file_errors.empty());

    // Implicit archetype built-in action association and explicit opt-out / override
    const auto girl_descriptor = Json{
        {"format", "hksr.character-package"}, {"schema", 2}, {"id", "girl-actor"}, {"display_name", "Girl"},
        {"source", {{"kind", "external"}, {"carrier", "exploration"}, {"archetype", "girl"},
                    {"appearance", {{"template_prefab", "Official/Girl.prefab"}, {"asset_directory", "assets"}}}}},
        {"presentation", {{"action_transitions", {{"official-girl-npc-actions", {{"wave", {{"exit", 0.8}, {"blend", 0.2}}}}}}}}}};
    const auto girl_pkg = ParseCharacterPackage(girl_descriptor.dump());
    Check(!girl_pkg.action_packages_set && girl_pkg.ImplicitArchetypeActionPackage() == "official-girl-npc-actions" &&
          girl_pkg.action_transitions.count("official-girl-npc-actions") == 1);

    auto girl_opt_out_json = girl_descriptor;
    girl_opt_out_json["action_packages"] = Json::array();
    girl_opt_out_json.erase("presentation");
    const auto girl_opt_out = ParseCharacterPackage(girl_opt_out_json.dump());
    Check(girl_opt_out.action_packages_set && !girl_opt_out.ImplicitArchetypeActionPackage().has_value());

    auto maid_json = girl_descriptor;
    maid_json["id"] = "maid-actor";
    maid_json["source"]["archetype"] = "maid";
    maid_json.erase("presentation");
    const auto maid_pkg = ParseCharacterPackage(maid_json.dump());
    Check(maid_pkg.ImplicitArchetypeActionPackage() == "official-maid-npc-actions");

    Check(registry.PublishNpcActionPackages(builtin_only) == 3);
    CharacterPlan girl_plan;
    girl_plan.package = girl_pkg;
    const auto girl_id = registry.Add("archetype-map", girl_plan);
    CharacterPlan opt_out_plan;
    opt_out_plan.package = girl_opt_out;
    const auto opt_out_id = registry.Add("archetype-map", opt_out_plan);
    CharacterPlan maid_plan;
    maid_plan.package = maid_pkg;
    const auto maid_id = registry.Add("archetype-map", maid_plan);
    Check(registry.Status(girl_id).action_package_errors.empty() &&
          registry.Status(opt_out_id).action_package_errors.empty() &&
          registry.Status(maid_id).action_package_errors.empty());

    ApplicationSnapshot archetype_snap;
    for (auto cid : {girl_id, opt_out_id, maid_id}) {
        auto st = registry.Status(cid);
        st.active = true;
        archetype_snap.characters.push_back(st);
    }
    const auto girl_tasks = CharacterTasks(archetype_snap, girl_id, "en");
    Check(std::any_of(girl_tasks.begin(), girl_tasks.end(), [](const auto& entry) {
        const auto* command = std::get_if<SelectCharacterAction>(&entry.command);
        const auto* npc = command ? std::get_if<NpcMotion>(&command->action.request) : nullptr;
        return npc && npc->package && npc->package->package_id == "official-girl-npc-actions" &&
               npc->package->action_key == "wave";
    }));
    const auto opt_out_tasks = CharacterTasks(archetype_snap, opt_out_id, "en");
    Check(opt_out_tasks.empty());
    const auto maid_tasks = CharacterTasks(archetype_snap, maid_id, "en");
    Check(maid_tasks.empty());

    std::cout << "NPC package codec/discovery/resolver/dependency/directory/logical persistence passed; local only.\n";
    return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
