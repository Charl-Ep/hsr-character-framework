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
