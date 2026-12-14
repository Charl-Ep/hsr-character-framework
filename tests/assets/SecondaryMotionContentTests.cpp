#include <cmath>
#include <fstream>
#include <hksr/framework/assets/MeshAssets.hpp>
#include <hksr/framework/assets/ModelPayload.hpp>
#include <hksr/framework/assets/SecondaryMotionAssets.hpp>
#include <iostream>
#include <nlohmann/json.hpp>
#include <Windows.h>
#include <stdexcept>
using namespace hksr::framework;
using Json = nlohmann::json;
void Check(bool ok) {
    if (!ok)
        throw std::runtime_error("secondary motion content test failed");
}
template <class F> void Reject(F f) {
    bool rejected = false;
    try {
        f();
    } catch (const std::exception &) {
        rejected = true;
    }
    Check(rejected);
}
Json Rig() {
    return Json::parse(R"({"format":"hksr.secondary-motion","schema":1,
      "nodes":[{"id":"root","path":"Head/Root","parent":"Head","local_position":[0,0,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]},
               {"id":"tip","path":"Head/Root/Tip","parent":"Head/Root","local_position":[-0.1,0,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]}],
      "spring_bones":[{"node":"Head/Root","child":"Head/Root/Tip","chain":"hair","bone_tag":"hair","bone_axis":[-1,0,0],"radius":0.001,"root_offset_blend":1,"use_each_bone_force_settings":true,"stiffness":0.04,"drag":0.7,"spring_force":[0,-0.0001,0],"dynamic_ratio":1,"threshold":0.01,"colliders":["chest"]}],
      "chains":[{"id":"hair","root":"Head/Root","reference_profile":{"template_root":"HairBA1_JNT"},"table_parameters":{"root_offset_blend":1,"dynamic_ratio":1,"stiffness":0.04,"drag":0.7}}],
      "colliders":[{"id":"chest","existing_anchor":"Chest"}]})");
}
int main(int argc, char **argv) {
    auto rig = Rig();
    rig["author_note"] = "rig";
    rig["nodes"][0]["author_note"] = "root";
    rig["nodes"][1]["author_note"] = "tip";
    rig["colliders"][0]["author_note"] = "reused collider";
    rig["chains"][0]["table_parameters"]["author_note"] = "authored tuning";
    auto parsed = ParseSecondaryMotion(rig.dump());
    Check(parsed.nodes.size() == 2 && parsed.bones.size() == 1 && parsed.bones[0].colliders[0] == "chest");

    // Segment contact: single object with defaults, explicit optional fields, multi-zone array, and invalid values.
    {
        Json sc_rig = Json::parse(R"({"format":"hksr.secondary-motion","schema":1,
          "nodes":[
            {"id":"a0","path":"Spine/A","parent":"Spine","local_position":[1,0,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]},
            {"id":"a1","path":"Spine/A/Tip","parent":"Spine/A","local_position":[0,-0.1,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]},
            {"id":"b0","path":"Spine/B","parent":"Spine","local_position":[0,0,1],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]},
            {"id":"b1","path":"Spine/B/Tip","parent":"Spine/B","local_position":[0,-0.1,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]},
            {"id":"c0","path":"Spine/C","parent":"Spine","local_position":[-1,0,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]},
            {"id":"c1","path":"Spine/C/Tip","parent":"Spine/C","local_position":[0,-0.1,0],"local_rotation":[0,0,0,1],"local_scale":[1,1,1]}
          ],
          "spring_bones":[
            {"node":"Spine/A","child":"Spine/A/Tip","chain":"A","bone_tag":"cloth","bone_axis":[0,-1,0],"radius":0.004,"root_offset_blend":1,"use_each_bone_force_settings":true,"stiffness":0.04,"drag":0.7,"spring_force":[0,-0.0001,0],"dynamic_ratio":1,"threshold":0.01,"colliders":["leg"]},
            {"node":"Spine/B","child":"Spine/B/Tip","chain":"B","bone_tag":"cloth","bone_axis":[0,-1,0],"radius":0.004,"root_offset_blend":1,"use_each_bone_force_settings":true,"stiffness":0.04,"drag":0.7,"spring_force":[0,-0.0001,0],"dynamic_ratio":1,"threshold":0.01,"colliders":["leg"]},
            {"node":"Spine/C","child":"Spine/C/Tip","chain":"C","bone_tag":"cloth","bone_axis":[0,-1,0],"radius":0.004,"root_offset_blend":1,"use_each_bone_force_settings":true,"stiffness":0.04,"drag":0.7,"spring_force":[0,-0.0001,0],"dynamic_ratio":1,"threshold":0.01,"colliders":["leg"]}
          ],
          "chains":[
            {"id":"A","root":"Spine/A","reference_profile":{"template_root":"Skirt_01"},"table_parameters":{"root_offset_blend":1,"dynamic_ratio":1,"stiffness":0.04,"drag":0.7}},
            {"id":"B","root":"Spine/B","reference_profile":{"template_root":"Skirt_02"},"table_parameters":{"root_offset_blend":1,"dynamic_ratio":1,"stiffness":0.04,"drag":0.7}},
            {"id":"C","root":"Spine/C","reference_profile":{"template_root":"Skirt_03"},"table_parameters":{"root_offset_blend":1,"dynamic_ratio":1,"stiffness":0.04,"drag":0.7}}
          ],
          "colliders":[{"id":"leg","existing_anchor":"Hip_L"}]})");

        // 1. Single-object form with defaults
        sc_rig["segment_contact"] = {
            {"basis", "Spine"},
            {"chains", {{{"id", "A"}, {"outward", {1, 0, 0}}}, {{"id", "B"}, {"outward", {0, 0, 1}}}, {{"id", "C"}, {"outward", {-1, 0, 0}}}}},
            {"colliders", {"leg"}},
        };
        SegmentContactAsset sc_single;
        ParseSecondaryMotion(sc_rig.dump(), nullptr, &sc_single);
        Check(sc_single.error.empty() && sc_single.inputs.size() == 1);
        const auto &z0 = sc_single.inputs[0];
        Check(z0.closed && std::abs(z0.margin - 0.005f) < 1e-6f && std::abs(z0.drape - 0.08f) < 1e-6f &&
              std::abs(z0.smoothing - 0.90f) < 1e-6f);

        // 2. Multi-zone array form (one closed ring + one open 2-chain panel with custom parameters)
        sc_rig["segment_contact"] = Json::array({
            sc_rig["segment_contact"],
            {
                {"basis", "Spine"},
                {"closed", false},
                {"margin", 0.003},
                {"drape", 0.0},
                {"smoothing", 0.5},
                {"chains", {{{"id", "A"}, {"outward", {1, 0, 0}}}, {{"id", "B"}, {"outward", {0, 0, 1}}}}},
                {"colliders", {"leg"}},
            },
        });
        SegmentContactAsset sc_multi;
        ParseSecondaryMotion(sc_rig.dump(), nullptr, &sc_multi);
        Check(sc_multi.error.empty() && sc_multi.inputs.size() == 2);
        const auto &z1 = sc_multi.inputs[1];
        Check(!z1.closed && z1.chains.size() == 2 && std::abs(z1.margin - 0.003f) < 1e-6f &&
              std::abs(z1.drape - 0.0f) < 1e-6f && std::abs(z1.smoothing - 0.5f) < 1e-6f);

        // 3. Invalid parameter / structure rejections (reported in SegmentContactAsset::error)
        const auto expect_sc_error = [](const Json &doc) {
            SegmentContactAsset sc;
            ParseSecondaryMotion(doc.dump(), nullptr, &sc);
            Check(!sc.error.empty() && sc.inputs.empty());
        };
        auto bad_sc = sc_rig;
        bad_sc["segment_contact"] = Json::array();
        expect_sc_error(bad_sc);

        bad_sc = sc_rig;
        bad_sc["segment_contact"][1]["closed"] = true; // only 2 chains on closed ring
        expect_sc_error(bad_sc);

        bad_sc = sc_rig;
        bad_sc["segment_contact"][1]["chains"] = {{{"id", "A"}, {"outward", {1, 0, 0}}}}; // only 1 chain on open strip
        expect_sc_error(bad_sc);

        bad_sc = sc_rig;
        bad_sc["segment_contact"][1]["margin"] = -0.001;
        expect_sc_error(bad_sc);

        bad_sc = sc_rig;
        bad_sc["segment_contact"][1]["drape"] = 1.5;
        expect_sc_error(bad_sc);

        bad_sc = sc_rig;
        bad_sc["segment_contact"][1]["smoothing"] = 0.99;
        expect_sc_error(bad_sc);
    }
    auto bad = rig;
    bad["spring_bones"][0]["colliders"] = {"missing"};
    Reject([&] { ParseSecondaryMotion(bad.dump()); });
    bad = rig;
    bad["nodes"][0]["local_rotation"] = {0, 0, 0, 0};
    Reject([&] { ParseSecondaryMotion(bad.dump()); });
    bad = rig;
    bad["chains"][0]["root"] = "Head/Root/Tip";
    Reject([&] { ParseSecondaryMotion(bad.dump()); });
    bad = rig;
    bad["colliders"][0]["radius"] = 1;
    Reject([&] { ParseSecondaryMotion(bad.dump()); });
    bad = rig;
    bad["nodes"][0]["path"] = "Head/../Root";
    Reject([&] { ParseSecondaryMotion(bad.dump()); });
    Json assets = {{"format", "hksr.model-assets"},
                   {"schema", 3},
                   {"material_source", "template"},
                   {"meshes", Json::array()},
                   {"material_only_roles", {{{"renderer", "Hair"}, {"slots", {0}}}}},
                   {"secondary_motion", "secondary-motion.json"}};
    Check(ParseAssetManifest(assets.dump()).secondary_motion_file == "secondary-motion.json");
    assets["schema"] = 2;
    Reject([&] { ParseAssetManifest(assets.dump()); });
    assets.erase("secondary_motion");
    Check(ParseAssetManifest(assets.dump()).secondary_motion_file.empty());
    assets["schema"] = 3;
    assets["secondary_motion"] = "../rig.json";
    Reject([&] { ParseAssetManifest(assets.dump()); });
    auto folder = std::filesystem::temp_directory_path() /
                  ("hksr-secondary-motion-content-" + std::to_string(GetCurrentProcessId()));
    std::filesystem::create_directories(folder / "Assets");
    {
        std::ofstream out(folder / "Assets" / "secondary-motion.json");
        out << rig.dump();
    }
    assets["secondary_motion"] = "secondary-motion.json";
    assets["author_note"] = "manifest";
    {
        std::ofstream out(folder / "Assets" / "assets.json");
        out << assets.dump();
    }
    CharacterPackage package;
    package.source = SourceKind::External;
    package.appearance.emplace();
    package.appearance->asset_directory = "Assets";
    std::vector<std::string> log;
    auto payload = LoadModelPayload(folder, package, [&](const auto &message) { log.push_back(message); });
    Check(payload.secondary_motion && payload.secondary_motion->bones.size() == 1);
    Check(log.size() == 5 && log[0].find("assets.json ignored unknown field \"author_note\"") != log[0].npos);
    Check(log[1].find("secondary-motion.json ignored unknown field \"author_note\"") != log[1].npos &&
          log[2].find("nodes[].\"author_note\"") != log[2].npos &&
          log[3].find("colliders[].\"author_note\"") != log[3].npos &&
          log[4].find("chains[].table_parameters.\"author_note\"") != log[4].npos);
    Check(LoadModelPayload(folder, package, [](const auto &) { throw std::runtime_error("log unavailable"); })
              .secondary_motion.has_value());
    std::filesystem::remove(folder / "Assets" / "secondary-motion.json");
    std::filesystem::remove(folder / "Assets" / "assets.json");
    std::filesystem::remove(folder / "Assets");
    std::filesystem::remove(folder);
    for (int i = 1; i < argc; ++i) {
        auto data = LoadSecondaryMotion(std::filesystem::u8path(argv[i]));
        std::cout << argv[i] << ": nodes=" << data.nodes.size() << " bones=" << data.bones.size()
                  << " chains=" << data.chains.size() << " colliders=" << data.colliders.size() << '\n';
    }
    std::cout << "Secondary motion content: schema isolation, references, TRS, worker payload and explicit "
                 "collider closure passed.\n";
}
