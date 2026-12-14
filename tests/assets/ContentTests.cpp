#include <hksr/framework/assets/CharacterPackage.hpp>
#include <hksr/framework/assets/MeshAssets.hpp>
#include <hksr/framework/assets/MaterialAssets.hpp>
#include <hksr/framework/assets/ModelPayload.hpp>
#include <hksr/framework/assets/CharacterPackageInputs.hpp>
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <hksr/framework/character/LocalInteraction.hpp>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

using namespace hksr::framework;
using Json = nlohmann::json;
static std::string stage = "startup";
static void Stage(std::string name) {
    stage = std::move(name);
    std::cout << "[content] " << stage << '\n';
}
static void Check(bool value) {
    if (!value)
        throw std::runtime_error("content check failed: " + stage);
}
static bool Rejected(const Json& row) {
    try {
        ParseCharacterPackage(row.dump());
        return false;
    } catch (const std::exception&) {
        return true;
    }
}
static bool AssetsRejected(const Json& row) {
    try {
        ParseAssetManifest(row.dump());
        return false;
    } catch (const std::exception&) {
        return true;
    }
}
static std::string ReadText(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    Check(bool(stream));
    return std::string((std::istreambuf_iterator<char>(stream)), {});
}
static bool MaterialsRejected(const std::vector<std::uint8_t>& bytes) {
    try {
        DecodeMaterialAssets(bytes);
        return false;
    } catch (const std::exception&) {
        return true;
    }
}
int main(int argc, char** argv) try {
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    Stage("synthetic schema/negative cases");
    Json mesh = {{"renderer", "Body"}, {"directory", "meshes/body"}, {"vertex_count", 3},
                 {"index_count", 3},   {"bone_paths", {"Root"}},     {"submeshes", {3}}};
    Json assets = {
        {"format", "chara-placement.template-overlay-assets-v1"}, {"material_source", "template"}, {"meshes", {mesh}}};
    auto manifest = ParseAssetManifest(assets.dump());
    Check(manifest.materials == MaterialSource::Template && manifest.meshes[0].submeshes[0].first_index == 0);
    auto bad = assets;
    bad["meshes"][0]["submeshes"] = {6};
    Check(AssetsRejected(bad));
    bad = assets;
    bad["meshes"][0]["submeshes"] = {2};
    Check(AssetsRejected(bad));
    bad = assets;
    bad["meshes"][0]["vertex_count"] = 1.5;
    Check(AssetsRejected(bad));
    bad = assets;
    bad["meshes"].push_back(mesh);
    Check(AssetsRejected(bad));
    bad = assets;
    bad["meshes"][0]["directory"] = "../body";
    Check(AssetsRejected(bad));
    bad = assets;
    bad["meshes"][0]["bone_paths"] = Json::array();
    Check(AssetsRejected(bad));
    Check(MaterialsRejected({}));
    auto mapped = assets;
    mapped["format"] = "hksr.model-assets";
    mapped["schema"] = 2;
    mapped["meshes"][0]["index_count"] = 15;
    mapped["meshes"][0]["submeshes"] = {3, 3, 3, 3, 3};
    mapped["meshes"][0]["material_template_slots"] = {2, 2, 2, 2, 2};
    mapped["material_only_roles"] = {{{"renderer", "Face"}, {"slots", {0}}}};
    const auto mapped_manifest = ParseAssetManifest(mapped.dump());
    const auto mapping = MaterialSlots(mapped_manifest);
    Check(mapping.size() == 6 && mapping[4].output_slot == 4 && mapping[4].source_slot == 2 &&
          mapping[5].output_role == 1 &&
          AssetRendererRoles(mapped_manifest) == std::vector<std::string>({"Body", "Face"}));
    auto annotated = mapped;
    annotated["author_note"] = "model";
    annotated["meshes"][0]["author_note"] = "mesh";
    annotated["material_only_roles"][0]["author_note"] = "material";
    std::vector<std::string> ignored;
    const auto annotated_manifest = ParseAssetManifest(annotated.dump(), &ignored);
    Check(ignored == std::vector<std::string>({"\"author_note\"", "meshes[].\"author_note\"",
                                              "material_only_roles[].\"author_note\""}) &&
          MaterialSlots(annotated_manifest).size() == mapping.size());
    mapped["meshes"][0]["visibility_label"] = "Outfit part";
    const auto legacy_vis = ParseAssetManifest(mapped.dump());
    Check(legacy_vis.meshes.front().visibility_label == "Outfit part" && legacy_vis.settings.size() == 1 &&
          legacy_vis.settings[0].id == "Body" && legacy_vis.settings[0].label == "Outfit part" &&
          legacy_vis.settings[0].kind == PackageSettingKind::Toggle && legacy_vis.settings[0].default_toggle &&
          legacy_vis.settings[0].renderers == std::vector<std::string>({"Body"}));
    auto cloned = mapped;
    Json derived = {{"renderer", "Skirt"}, {"clone_from", "Body"}, {"directory", "meshes/skirt"},
                    {"vertex_count", 3},   {"index_count", 3},     {"bone_paths", {"Root"}},
                    {"submeshes", {3}},    {"material_template_slots", {3}}};
    cloned["meshes"].push_back(derived);
    const auto cloned_manifest = ParseAssetManifest(cloned.dump());
    Check(cloned_manifest.meshes.size() == 2 && cloned_manifest.meshes[1].clone_from == "Body");
    bad = cloned;
    bad["meshes"][1]["clone_from"] = "Skirt";
    Check(AssetsRejected(bad));
    bad = cloned;
    bad["meshes"][1]["clone_from"] = "";
    Check(AssetsRejected(bad));
    bad = mapped;
    bad["meshes"][0]["material_template_slots"] = {2};
    Check(AssetsRejected(bad));
    bad = mapped;
    bad["meshes"][0]["material_template_slots"][0] = -1;
    Check(AssetsRejected(bad));
    bad = mapped;
    bad["material_only_roles"][0]["slots"] = {0, 0};
    Check(AssetsRejected(bad));
    bad = mapped;
    bad["material_only_roles"][0]["renderer"] = "Body";
    Check(AssetsRejected(bad));
    bad = mapped;
    bad["material_only_roles"][0]["slot"] = 0;
    bad["material_only_roles"][0].erase("slots");
    Check(AssetsRejected(bad));
    bad = mapped;
    bad["format"] = "chara-placement.template-overlay-assets-v1";
    Check(AssetsRejected(bad));
    mapped["meshes"] = Json::array();
    Check(ParseAssetManifest(mapped.dump()).material_only_roles.size() == 1);
    Json npc = {{"format", "hksr.character-package"},
                {"schema", 1},
                {"id", "sample"},
                {"display_name", "sample"},
                {"source", {{"kind", "official"}, {"npc_id", 1217}}}};
    auto value = ParseCharacterPackage(npc.dump());
    Check(value.npc_id == 1217 && !value.appearance);
    // Package JSON is UTF-8. Preserve valid non-ASCII names and reject raw
    // CP936 bytes instead of silently accepting a locale-dependent descriptor.
    const std::string utf8_name = "\xe5\xbf\x8d\xe9\x87\x8e\xe5\xbf\x8d";
    auto unicode = npc;
    unicode["display_name"] = utf8_name;
    Check(ParseCharacterPackage(unicode.dump()).display_name == utf8_name);
    auto invalid_utf8 = unicode.dump();
    const auto name_at = invalid_utf8.find(utf8_name);
    Check(name_at != std::string::npos);
    invalid_utf8.replace(name_at, utf8_name.size(), "\xc8\xcc", 2);
    bool encoding_rejected = false;
    try {
        ParseCharacterPackage(invalid_utf8);
    } catch (const std::exception&) {
        encoding_rejected = true;
    }
    Check(encoding_rejected);
    auto external = npc;
    external["source"]["kind"] = "external";
    Check(Rejected(external));
    external["source"]["appearance"] = {{"template_prefab", "Character.prefab"},
                                        {"character_config", "Character.json"},
                                        {"asset_directory", "assets"},
                                        {"blendshape", "none"}};
    value = ParseCharacterPackage(external.dump());
    Check(value.appearance->shapes == ShapeData::None && value.appearance->asset_directory == "assets");
    auto invalid = external;
    invalid["source"]["appearance"]["asset_directory"] = "../other";
    Check(Rejected(invalid));
    invalid = external;
    invalid["source"]["appearance"]["asset_directory"] = "C:\\other";
    Check(Rejected(invalid));
    invalid = external;
    invalid["animation_states"] = {"Skill01"};
    Check(Rejected(invalid));
    invalid = npc;
    invalid["source"]["npc_id"] = -1;
    Check(Rejected(invalid));
    invalid = npc;
    invalid["source"]["npc_id"] = 1.5;
    Check(Rejected(invalid));
    invalid = external;
    invalid["source"]["appearance"]["blendshape"] = "adapt_any_mesh";
    Check(Rejected(invalid));
    Stage("independent local interaction input");
    auto interactive = external;
    interactive["schema"] = 2;
    interactive["source"].erase("npc_id");
    interactive["source"]["freestyle"] = {{"character", "NPC_Test"}, {"config", "Config/Test.json"}};
    interactive["local_interaction"] = Json::parse(R"json({
        "look_at_player": true,
        "start": "start",
        "enter": {"event": "greet"},
        "events": {"greet": {"sound": "LocalCue"}},
        "dialogue": {"start": {"text":"Hello", "choices":[{"label":"Go", "next":"done"}]},
                     "done": {"text":"Goodbye"}}
    })json");
    const auto interaction = ParseCharacterPackage(interactive.dump()).local_interaction;
    Check(interaction && interaction->look_at_player && !interaction->distance_set &&
          interaction->events.at("greet").sound == "LocalCue" &&
          interaction->dialogue.at("start").choices[0].next == "done" && interaction->HasProximity());
    auto carrier = interactive;
    carrier["source"].erase("freestyle");
    carrier["source"]["carrier"] = "exploration";
    carrier["source"]["archetype"] = "girl";
    carrier["presentation"] = {
        {"shoes_type", "barefoot"},
        {"foot_scale", {0.8f, 0.8f, 0.8f}},
        {"expression_profile",
         {{"graph", {{"asset", "Official/Graph.asset"}, {"animator", "joint_skin_GRP"}, {"face", "Face"}}},
          {"poses", {{"kind", "package"}, {"file", "expressions/poses.json"}}}}}};
    const auto parsed_carrier = ParseCharacterPackage(carrier.dump());
    Check(parsed_carrier.carrier == CarrierKind::Exploration && parsed_carrier.UsesExplorationCarrier() &&
          parsed_carrier.archetype == hksr::api::ExplorationArchetype::Girl &&
          parsed_carrier.shoes_type == "barefoot" && parsed_carrier.foot_scale.has_value() &&
          parsed_carrier.foot_scale->x == 0.8f && parsed_carrier.expression_profile &&
          parsed_carrier.expression_profile->external_graph.has_value() &&
          parsed_carrier.expression_profile->external_graph->bundle_file.empty() &&
          parsed_carrier.expression_profile->graph_asset == "Official/Graph.asset");
    auto direct_carrier = interactive;
    direct_carrier["source"].erase("freestyle");
    direct_carrier["source"]["carrier"] = "direct_visual";
    const auto parsed_direct = ParseCharacterPackage(direct_carrier.dump());
    Check(parsed_direct.carrier == CarrierKind::DirectVisual && !parsed_direct.UsesExplorationCarrier());
    invalid = direct_carrier;
    invalid["source"]["archetype"] = "girl";
    Check(Rejected(invalid));
    invalid = carrier;
    invalid["source"]["carrier"] = "unknown_carrier";
    Check(Rejected(invalid));
    invalid = carrier;
    invalid["source"]["archetype"] = "unknown_rig";
    Check(Rejected(invalid));
    invalid = interactive;
    invalid["local_interaction"]["unknown_key"] = 1;
    Check(Rejected(invalid));
    invalid = interactive;
    invalid["presentation"] = {{"shoes_type", ""}};
    Check(Rejected(invalid));
    invalid = carrier;
    invalid["presentation"]["foot_scale"] = {0.f, 1.f, 1.f};
    Check(Rejected(invalid));
    invalid = interactive;
    invalid["local_interaction"]["dialogue"]["start"]["choices"][0]["next"] = "missing";
    Check(Rejected(invalid));
    invalid = interactive;
    invalid["local_interaction"]["enter"]["event"] = "missing";
    Check(Rejected(invalid));
    invalid = interactive;
    invalid["local_interaction"]["exit_distance"] = 1;
    Check(Rejected(invalid));
    {
        Stage("parse exploration source.controller modes");
        auto make_exploration = [] {
            return nlohmann::json{
                {"format", "hksr.character-package"},
                {"schema", 2},
                {"id", "ctrl-test"},
                {"display_name", "Controller Test"},
                {"source",
                 {{"kind", "external"},
                  {"carrier", "exploration"},
                  {"archetype", "miss"},
                  {"appearance",
                   {{"art", {{"bundle", "art/char.bundle"}, {"asset", "assets/char/prefab.prefab"}}},
                    {"asset_directory", "assets"}}}}}};
        };
        // 1. Default omitted controller -> Template mode
        const auto def_pkg = ParseCharacterPackage(make_exploration().dump());
        Check(def_pkg.archetype == hksr::api::ExplorationArchetype::Miss);
        Check(def_pkg.controller.mode == hksr::api::ExplorationControllerMode::Template);
        Check(def_pkg.controller.bundle_file.empty());
        Check(!def_pkg.controller.bind_common_clips.has_value());
        Check(def_pkg.controller.clip_overrides.empty());

        // 2. Template mode with logical and bundle clip_overrides
        auto tpl = make_exploration();
        tpl["source"]["controller"] = {
            {"mode", "template"},
            {"clip_overrides",
             {{"StandBy", "Characters/Avatar/00_Common/Animation/Lady/Avatar_Lady_Adv_Ani_StandBy.fbx"},
              {"Walk", {{"bundle", "clips/walk.bundle"}, {"asset", "assets/clips/walk.anim"}}}}}};
        const auto tpl_pkg = ParseCharacterPackage(tpl.dump());
        Check(tpl_pkg.controller.mode == hksr::api::ExplorationControllerMode::Template);
        Check(tpl_pkg.controller.clip_overrides.size() == 2);
        Check(tpl_pkg.controller.clip_overrides.at("StandBy").logical_path ==
              "Characters/Avatar/00_Common/Animation/Lady/Avatar_Lady_Adv_Ani_StandBy.fbx");
        Check(tpl_pkg.controller.clip_overrides.at("Walk").bundle_file == "clips/walk.bundle");
        Check(tpl_pkg.controller.clip_overrides.at("Walk").asset_address == "assets/clips/walk.anim");

        // 3. ArtEmbedded mode
        auto art_ctrl = make_exploration();
        art_ctrl["source"]["controller"] = {{"mode", "art"}};
        const auto art_pkg = ParseCharacterPackage(art_ctrl.dump());
        Check(art_pkg.controller.mode == hksr::api::ExplorationControllerMode::ArtEmbedded);

        // 4. CustomBundle mode (inferred from bundle + asset, optional bind_common)
        auto bundle_ctrl = make_exploration();
        bundle_ctrl["source"]["controller"] = {
            {"bundle", "ctrl/custom.bundle"},
            {"asset", "assets/ctrl/custom.controller"},
            {"bind_common", true}};
        const auto bundle_pkg = ParseCharacterPackage(bundle_ctrl.dump());
        Check(bundle_pkg.controller.mode == hksr::api::ExplorationControllerMode::CustomBundle);
        Check(bundle_pkg.controller.bundle_file == "ctrl/custom.bundle");
        Check(bundle_pkg.controller.asset_address == "assets/ctrl/custom.controller");
        Check(bundle_pkg.controller.bind_common_clips == std::optional<bool>(true));

        // 5. Rejections
        auto bad_ctrl = make_exploration();
        bad_ctrl["source"]["carrier"] = "direct_visual";
        bad_ctrl["source"].erase("archetype");
        bad_ctrl["source"]["controller"] = {{"mode", "art"}};
        Check(Rejected(bad_ctrl));
        bad_ctrl = make_exploration();
        bad_ctrl["source"]["controller"] = {{"mode", "template"}, {"bundle", "a.bundle"}, {"asset", "a"}};
        Check(Rejected(bad_ctrl));
        bad_ctrl = make_exploration();
        bad_ctrl["source"]["controller"] = {{"mode", "art"}, {"bundle", "a.bundle"}, {"asset", "a"}};
        Check(Rejected(bad_ctrl));
        bad_ctrl = make_exploration();
        bad_ctrl["source"]["controller"] = {{"mode", "bundle"}, {"bundle", "../escape.bundle"}, {"asset", "a"}};
        Check(Rejected(bad_ctrl));
        bad_ctrl = make_exploration();
        bad_ctrl["source"]["controller"] = {{"mode", "bundle"}, {"bundle", "ok.bundle"}};
        Check(Rejected(bad_ctrl));
        bad_ctrl = make_exploration();
        bad_ctrl["source"]["controller"] = {{"mode", "template"}, {"unknown", 1}};
        Check(Rejected(bad_ctrl));
        bad_ctrl = make_exploration();
        bad_ctrl["source"]["controller"] = {{"mode", "template"}, {"clip_overrides", {{"StandBy", 123}}}};
        Check(Rejected(bad_ctrl));
    }
    for (int i = 1; i < argc; ++i) {
        Stage(std::string("read package: ") + argv[i]);
        std::ifstream stream(argv[i], std::ios::binary);
        Check(bool(stream));
        std::string text((std::istreambuf_iterator<char>(stream)), {});
        Stage("parse character package");
        const auto package = ParseCharacterPackage(text);
        Check(!package.id.empty());
        std::cout << package.id << " parsed\n";
        Stage("LoadCharacterPackageInputs: model, materials, textures, expressions");
        const auto inputs =
            LoadCharacterPackageInputs(std::filesystem::u8path(argv[i]).parent_path(), package);
        Stage("verify loaded character package inputs");
        if (package.expression_profile) {
            if (!inputs.expression || !inputs.expression_error.empty())
                throw std::runtime_error("expression input: " + inputs.expression_error);
            std::cout << "  " << inputs.expression->choices.size()
                      << " expression choices read; no native initialization\n";
        }
        if (!package.actions_file.empty()) {
            if (!inputs.local_actions || !inputs.local_actions_error.empty())
                throw std::runtime_error("local actions input: " + inputs.local_actions_error);
            std::cout << "  " << inputs.local_actions->actions.size()
                      << " bundled actions read (" << inputs.local_actions->id << ")\n";
        }
        if (package.source == SourceKind::External) {
            Check(bool(inputs.model));
            const auto &payload = *inputs.model;
            const auto root = std::filesystem::u8path(argv[i]).parent_path() /
                              std::filesystem::u8path(package.appearance->asset_directory);
            const auto supplied = ParseAssetManifest(ReadText(root / "assets.json"));
            Stage("verify secondary motion payload");
            Check(supplied.secondary_motion_file.empty() == !payload.secondary_motion.has_value());
            if (payload.secondary_motion) {
                const auto& rig = *payload.secondary_motion;
                std::cout << "  " << rig.nodes.size() << " rig nodes, " << rig.bones.size() << " spring bones, "
                          << rig.chains.size() << " chains, " << rig.colliders.size() << " colliders read\n";
            }
            std::size_t vertices = 0;
            for (const auto& description : supplied.meshes) {
                Stage("verify mesh payload: " + description.renderer);
                const auto data = LoadMeshData(root, description);
                Check(data.positions.size() == description.vertex_count &&
                      data.indices.size() == description.index_count);
                Check(data.bindposes.size() == description.bone_paths.size());
                vertices += data.positions.size();
            }
            if (!supplied.meshes.empty()) {
                Stage("negative mesh byte-count mutation");
                auto wrong = supplied.meshes.front();
                ++wrong.vertex_count;
                bool failed = false;
                try {
                    LoadMeshData(root, wrong);
                } catch (const std::exception &) {
                    failed = true;
                }
                Check(failed); // real byte layout, not a textual source-code check
            }
            Check(payload.meshes.size() == supplied.meshes.size());
            std::cout << "  " << supplied.meshes.size() << " mesh payloads loaded, " << vertices
                      << " vertices\n";
            if (supplied.materials == MaterialSource::Package) {
                Stage("verify material slot mappings");
                const auto materials =
                    LoadMaterialAssets(root / std::filesystem::u8path(supplied.material_file));
                for (const auto &material : materials.materials) {
                    const auto slots = MaterialSlots(supplied);
                    Check(std::any_of(slots.begin(), slots.end(), [&](const auto &slot) {
                        return slot.output_role == material.renderer_role &&
                               slot.output_slot == material.slot;
                    }));
                }
                Stage("verify texture payload byte counts");
                for (const auto& texture : materials.textures)
                    Check(std::filesystem::file_size(root / std::filesystem::u8path(texture.payload)) ==
                          texture.payload_bytes);
                std::cout << "  " << materials.materials.size() << " materials, " << materials.textures.size()
                          << " texture descriptors; no texture upload\n";
                const auto binary = ReadText(root / std::filesystem::u8path(supplied.material_file));
                std::vector<std::uint8_t> bytes(binary.begin(), binary.end());
                auto broken = bytes;
                Stage("negative material truncation");
                broken.pop_back();
                Check(MaterialsRejected(broken));
                if (!materials.textures.empty()) {
                    broken = bytes;
                    Stage("negative material version");
                    broken[8] = 3;
                    Check(MaterialsRejected(broken));
                    broken = bytes;
                    Stage("negative material name offset");
                    broken[32] = 255;
                    broken[33] = 255;
                    broken[34] = 255;
                    broken[35] = 255;
                    Check(MaterialsRejected(broken));
                    // The old payload digest is not a prerequisite and is never
                    // recomputed. Shader property IDs are also not runtime keys.
                    auto changed = bytes;
                    Stage("legacy digest independence");
                    changed[32 + 68] ^= 255;
                    Check(DecodeMaterialAssets(changed).textures[0].name == materials.textures[0].name);
                }
            }
        }
    }
    std::cout << "Content behavior tests passed; no game acceptance implied.\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "[content] failure at " << stage << ": " << error.what() << '\n';
    return 1;
}
