#include <hksr/framework/assets/ArchetypeAssets.hpp>
#include <hksr/framework/assets/CharacterPackage.hpp>
#include <hksr/framework/assets/LocatedPackageInputs.hpp>
#include <hksr/framework/assets/MaterialAssets.hpp>
#include <hksr/framework/assets/MeshAssets.hpp>
#include <hksr/framework/assets/NpcActionPackage.hpp>
#include <hksr/framework/assets/PackageArchive.hpp>
#include <hksr/framework/assets/PoseDrivers.hpp>
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <Windows.h>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace hksr::framework;
using Json = nlohmann::json;

void Check(bool ok, const char* msg) {
    if (!ok)
        throw std::runtime_error(msg);
}

template <class F> void Reject(F fn, const char* msg) {
    bool threw = false;
    try {
        fn();
    } catch (const std::exception&) {
        threw = true;
    }
    if (!threw)
        throw std::runtime_error(msg);
}

std::uint32_t Crc32(const std::uint8_t* data, std::size_t len) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

void AppendU16(std::vector<std::uint8_t>& dst, std::uint16_t v) {
    dst.push_back(static_cast<std::uint8_t>(v & 0xFF));
    dst.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
}

void AppendU32(std::vector<std::uint8_t>& dst, std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
        dst.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFF));
}

// Encodes raw bytes as a single uncompressed RFC 1951 deflate block (BTYPE=00, BFINAL=1)
// so we can test both ZIP_STORED (method 0) and ZIP_DEFLATE (method 8) with zero external libs.
std::vector<std::uint8_t> DeflateStoredBlock(const std::vector<std::uint8_t>& data) {
    Check(data.size() <= 65535, "test deflate block too large");
    std::vector<std::uint8_t> out;
    out.push_back(0x01); // BFINAL=1, BTYPE=00
    const std::uint16_t len = static_cast<std::uint16_t>(data.size());
    const std::uint16_t nlen = static_cast<std::uint16_t>(~len);
    AppendU16(out, len);
    AppendU16(out, nlen);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

struct ZipSpecEntry {
    std::string name;
    std::vector<std::uint8_t> data;
    bool deflate = false;
};

void WriteTestZip(const std::filesystem::path& path, const std::vector<ZipSpecEntry>& entries) {
    std::vector<std::uint8_t> buf;
    struct CdRec {
        std::string name;
        std::uint16_t method;
        std::uint32_t crc, comp, uncomp, local_off;
    };
    std::vector<CdRec> cds;
    for (const auto& e : entries) {
        const std::uint32_t local_off = static_cast<std::uint32_t>(buf.size());
        const std::uint32_t crc = Crc32(e.data.data(), e.data.size());
        const auto payload = e.deflate ? DeflateStoredBlock(e.data) : e.data;
        const std::uint16_t method = e.deflate ? 8 : 0;
        AppendU32(buf, 0x04034B50u);
        AppendU16(buf, 20);
        AppendU16(buf, 0);
        AppendU16(buf, method);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU32(buf, crc);
        AppendU32(buf, static_cast<std::uint32_t>(payload.size()));
        AppendU32(buf, static_cast<std::uint32_t>(e.data.size()));
        AppendU16(buf, static_cast<std::uint16_t>(e.name.size()));
        AppendU16(buf, 0);
        buf.insert(buf.end(), e.name.begin(), e.name.end());
        buf.insert(buf.end(), payload.begin(), payload.end());
        cds.push_back({e.name, method, crc, static_cast<std::uint32_t>(payload.size()),
                       static_cast<std::uint32_t>(e.data.size()), local_off});
    }
    const std::uint32_t cd_off = static_cast<std::uint32_t>(buf.size());
    for (const auto& c : cds) {
        AppendU32(buf, 0x02014B50u);
        AppendU16(buf, 20);
        AppendU16(buf, 20);
        AppendU16(buf, 0);
        AppendU16(buf, c.method);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU32(buf, c.crc);
        AppendU32(buf, c.comp);
        AppendU32(buf, c.uncomp);
        AppendU16(buf, static_cast<std::uint16_t>(c.name.size()));
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU16(buf, 0);
        AppendU32(buf, 0);
        AppendU32(buf, c.local_off);
        buf.insert(buf.end(), c.name.begin(), c.name.end());
    }
    const std::uint32_t cd_size = static_cast<std::uint32_t>(buf.size()) - cd_off;
    AppendU32(buf, 0x06054B50u);
    AppendU16(buf, 0);
    AppendU16(buf, 0);
    AppendU16(buf, static_cast<std::uint16_t>(cds.size()));
    AppendU16(buf, static_cast<std::uint16_t>(cds.size()));
    AppendU32(buf, cd_size);
    AppendU32(buf, cd_off);
    AppendU16(buf, 0);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    Check(bool(out), "cannot write test zip");
    out.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
    Check(bool(out), "failed writing test zip");
}

std::vector<std::uint8_t> BytesOf(std::string_view s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

template <class T> std::vector<std::uint8_t> BytesOfVec(const std::vector<T>& v) {
    std::vector<std::uint8_t> out(v.size() * sizeof(T));
    if (!out.empty())
        std::memcpy(out.data(), v.data(), out.size());
    return out;
}

std::vector<std::uint8_t> BuildSampleCpmat03() {
#pragma pack(push, 1)
    struct H3 {
        char magic[8];
        std::uint32_t version, textures, materials, keywords, disabled_passes, properties, strings;
    };
    struct Tex {
        std::uint32_t name_off, name_len, path_off, path_len, w, h, fmt, mips;
        std::int32_t linear, filter, aniso;
        float mip_bias;
        std::int32_t wrap[3];
        std::uint64_t bytes;
        std::uint8_t digest[32];
    };
    struct Mat3 {
        std::uint32_t role, slot, name_off, name_len, shader_off, shader_len;
        std::uint32_t kw_start, kw_count, dp_start, dp_count, prop_start, prop_count;
        std::int32_t queue;
    };
    struct Span {
        std::uint32_t off, len;
    };
    struct Prop {
        std::uint32_t off, len;
        std::int32_t id;
        std::uint32_t kind;
        float value[4];
        std::int32_t tex;
        float st[4];
    };
#pragma pack(pop)
    std::string strings;
    auto add_str = [&](const std::string& s) -> Span {
        Span sp{static_cast<std::uint32_t>(strings.size()), static_cast<std::uint32_t>(s.size())};
        strings += s;
        strings.push_back('\0');
        return sp;
    };
    const auto s_tname = add_str("MainTex");
    const auto s_tpath = add_str("textures/main.rgba");
    const auto s_mname = add_str("Body_Mat0");
    const auto s_shader = add_str("miHoYo/CRP_Character/CharacterBase");
    const auto s_kw = add_str("_RIM_BACKLIGHT_ON");
    const auto s_dp = add_str("ShadowCaster");
    const auto s_pcolor = add_str("_Color");
    const auto s_pmaintex = add_str("_MainTex");

    H3 h{};
    std::memcpy(h.magic, "CPMAT03\0", 8);
    h.version = 3;
    h.textures = 1;
    h.materials = 1;
    h.keywords = 1;
    h.disabled_passes = 1;
    h.properties = 2;
    h.strings = static_cast<std::uint32_t>(strings.size());

    Tex t{};
    t.name_off = s_tname.off; t.name_len = s_tname.len;
    t.path_off = s_tpath.off; t.path_len = s_tpath.len;
    t.w = 1; t.h = 1; t.fmt = 4; t.mips = 1; t.linear = 0; t.filter = 1; t.aniso = 1;
    t.bytes = 4;

    Mat3 m{};
    m.role = 0; m.slot = 0;
    m.name_off = s_mname.off; m.name_len = s_mname.len;
    m.shader_off = s_shader.off; m.shader_len = s_shader.len;
    m.kw_start = 0; m.kw_count = 1;
    m.dp_start = 0; m.dp_count = 1;
    m.prop_start = 0; m.prop_count = 2;
    m.queue = 2000;

    Prop p0{};
    p0.off = s_pcolor.off; p0.len = s_pcolor.len; p0.kind = 0;
    p0.value[0] = 1.f; p0.value[1] = 0.5f; p0.value[2] = 0.25f; p0.value[3] = 1.f;
    p0.tex = -1;

    Prop p1{};
    p1.off = s_pmaintex.off; p1.len = s_pmaintex.len; p1.kind = 4;
    p1.tex = 0;
    p1.st[0] = 1.f; p1.st[1] = 1.f; p1.st[2] = 0.f; p1.st[3] = 0.f;

    std::vector<std::uint8_t> out;
    auto push = [&](const auto& obj) {
        const auto* ptr = reinterpret_cast<const std::uint8_t*>(&obj);
        out.insert(out.end(), ptr, ptr + sizeof(obj));
    };
    push(h);
    push(t);
    push(m);
    push(s_kw);
    push(s_dp);
    push(p0);
    push(p1);
    out.insert(out.end(), strings.begin(), strings.end());
    return out;
}

void Run() {
    // 1. Schema 3 CharacterPackage validation
    Json pkg3 = {
        {"format", "hksr.character-package"},
        {"schema", 3},
        {"id", "shinobu-v3"},
        {"display_name", "Shinobu"},
        {"source", {
            {"kind", "external"},
            {"carrier", "exploration"},
            {"archetype", "girl"},
            {"appearance", {
                {"asset_directory", "assets"},
                {"skeleton", "assets/skeleton.json"},
                {"components", "assets/components.json"}
            }}
        }},
        {"presentation", {
            {"expression_profile", {
                {"graph", {
                    {"use_archetype_clips", true},
                    {"clips_bundle", "expressions/clips.bundle"},
                    {"eye_clips", {"shinobu_eye_close01"}}
                }},
                {"poses", {{"kind", "package"}, {"file", "expressions/poses.json"}}}
            }}
        }},
        {"actions_file", "actions/npc-actions.json"}
    };
    const auto parsed_pkg = ParseCharacterPackage(pkg3.dump());
    Check(parsed_pkg.source == SourceKind::External && parsed_pkg.appearance &&
          parsed_pkg.appearance->independent_art &&
          parsed_pkg.appearance->skeleton_file == "assets/skeleton.json" &&
          parsed_pkg.appearance->components_file == "assets/components.json" &&
          parsed_pkg.UsesExplorationCarrier() &&
          parsed_pkg.expression_profile && parsed_pkg.expression_profile->clip_bundle_graph,
          "schema 3 character package parse mismatch");

    // Reject legacy specific-character fields in schema 3
    {
        auto bad = pkg3;
        bad["source"]["appearance"]["template_prefab"] = "Klara.prefab";
        Reject([&] { ParseCharacterPackage(bad.dump()); }, "schema 3 accepted template_prefab");
    }
    {
        auto bad = pkg3;
        bad["source"]["npc_id"] = 1107;
        Reject([&] { ParseCharacterPackage(bad.dump()); }, "schema 3 accepted npc_id");
    }

    // 2. Schema 4 AssetManifest validation
    Json manifest4 = {
        {"format", "hksr.model-assets"},
        {"schema", 4},
        {"materials", "materials.bin"},
        {"meshes", {{
            {"renderer", "Body"},
            {"directory", "meshes/body"},
            {"vertex_count", 3},
            {"index_count", 3},
            {"bone_paths", {"Root_M"}},
            {"submeshes", {3}},
            {"root_bone_path", "Root_M"},
            {"layer", 0},
            {"shadow_casting_mode", 1},
            {"receive_shadows", true},
            {"light_probe_usage", 1},
            {"update_when_offscreen", false},
            {"quality", 0},
            {"local_bounds", {{"center", {0.0, 0.5, 0.0}}, {"extents", {0.4, 0.7, 0.3}}}}
        }}}
    };
    const auto m4 = ParseAssetManifest(manifest4.dump());
    Check(m4.standalone_materials && m4.meshes.size() == 1 && m4.meshes[0].has_local_bounds &&
          m4.meshes[0].root_bone_path == "Root_M", "schema 4 manifest parse mismatch");
    {
        auto bad = manifest4;
        bad["material_source"] = "template";
        Reject([&] { ParseAssetManifest(bad.dump()); }, "schema 4 accepted template materials");
    }
    {
        auto bad = manifest4;
        bad["meshes"][0]["material_template_slots"] = {0};
        Reject([&] { ParseAssetManifest(bad.dump()); }, "schema 4 accepted material_template_slots");
    }

    // 3. CPMAT03 decode
    const auto mat_bytes = BuildSampleCpmat03();
    const auto decoded_mat = DecodeMaterialAssets(mat_bytes);
    Check(decoded_mat.textures.size() == 1 && decoded_mat.materials.size() == 1 &&
          decoded_mat.materials[0].shader == "miHoYo/CRP_Character/CharacterBase" &&
          decoded_mat.materials[0].keywords.size() == 1 &&
          decoded_mat.materials[0].disabled_passes.size() == 1 &&
          decoded_mat.materials[0].disabled_passes[0] == "ShadowCaster" &&
          decoded_mat.materials[0].properties.size() == 2,
          "CPMAT03 decode mismatch");

    // 4. Schema 2 NpcActionPackage: allow 00_Common + local bundle, reject character paths
    Json act2 = {
        {"format", "hksr.npc-action-package"},
        {"schema", 2},
        {"id", "shinobu-actions"},
        {"display_name", "Shinobu"},
        {"actions", {
            {"attack1", {
                {"indexed_name", "Attack1"},
                {"expected_body", {
                    {"start_bundle", "actions/clips.bundle"},
                    {"start_address", "shinobu_attack01"},
                    {"loop_path", "Characters/Avatar/00_Common/Animation/Girl/Avatar_Girl_Adv_Ani_StandBy.fbx"}
                }}
            }}
        }}
    };
    const auto parsed_act = ParseNpcActionPackage(act2.dump());
    Check(parsed_act.actions.at("attack1").start_bundle == "actions/clips.bundle" &&
          parsed_act.actions.at("attack1").start_address == "shinobu_attack01",
          "schema 2 action parse mismatch");
    {
        auto bad = act2;
        bad["actions"]["attack1"]["expected_body"] = {
            {"start_path", "Characters/Avatar/Sparkle/Ani/Attack01.fbx"},
            {"loop_path", ""}
        };
        Reject([&] { ParseNpcActionPackage(bad.dump()); }, "schema 2 accepted non-00_Common path");
    }

    // 5. Full end-to-end .zip ReadLocatedPackage with Archetype assets root
    const auto temp_root = std::filesystem::temp_directory_path() /
        ("hksr-independent-pkg-test-" + std::to_string(GetCurrentProcessId()) + "-" +
         std::to_string(GetTickCount64()));
    std::filesystem::create_directories(temp_root / "Assets" / "archetypes");
    struct Cleanup {
        std::filesystem::path root;
        ~Cleanup() {
            SetArchetypeAssetsRoot({});
            std::error_code ec;
            std::filesystem::remove_all(root, ec);
        }
    } cleanup{temp_root};

    // Fake archetype Layer 2 files under temp Assets/archetypes/
    {
        std::ofstream f(temp_root / "Assets" / "archetypes" / "girl-avatar.bundle", std::ios::binary);
        f << "FAKE_AVATAR_BUNDLE";
    }
    {
        std::ofstream f(temp_root / "Assets" / "archetypes" / "girl-expressions.bundle", std::ios::binary);
        f << "FAKE_EMO_BUNDLE";
    }
    {
        Json defs = {
            {"format", "hksr.archetype-defaults"},
            {"schema", 1},
            {"face_animator_path", "Root_M/Head_M/joint_skin_GRP"},
            {"face_renderer_name", "Face"},
            {"mask_renderer_name", "Face_Mask"},
            {"expression_defaults", {
                {"brow", "Emo_Girl_Brow_Default"},
                {"eye", "Emo_Girl_Eye_Default"},
                {"mouth", "Emo_Girl_Mouth_Default"},
                {"eye_close", "Emo_Girl_Eye_Blink"}
            }},
            {"expression_masks", {
                {"left_eye", {"Eye_L"}}, {"right_eye", {"Eye_R"}}, {"eye", {"Eye_L", "Eye_R"}},
                {"left_brow", {"Brow_L"}}, {"right_brow", {"Brow_R"}}, {"mouth", {"Mouth_M"}}
            }},
            {"brow_clips", {"Emo_Girl_Brow_Default"}},
            {"eye_clips", {"Emo_Girl_Eye_Default", "Emo_Girl_Eye_Blink"}},
            {"mouth_clips", {"Emo_Girl_Mouth_Default"}}
        };
        std::ofstream f(temp_root / "Assets" / "archetypes" / "girl-defaults.json", std::ios::binary);
        f << defs.dump();
    }
    SetArchetypeAssetsRoot(temp_root / "Assets");

    Json skeleton = {
        {"format", "hksr.skeleton"},
        {"schema", 1},
        {"nodes", {
            {{"path", "Root_M"}, {"local_position", {0, 0, 0}}, {"local_rotation", {0, 0, 0, 1}}, {"local_scale", {1, 1, 1}}}
        }}
    };
    Json components = {
        {"format", "hksr.art-components"},
        {"schema", 1}
    };
    Json poses = {
        {"format", "hksr.expression-poses"},
        {"schema", 1},
        {"poses", {{{"id", "smile"}, {"brow", Json::array()}, {"eye", Json::array()}, {"mouth", Json::array()}}}}
    };

    BoneWeights bw{};
    bw.weights[0] = 1.f;
    const std::string stored_bundle_magic = "UNITYFS_STORED_BUNDLE_TEST_PAYLOAD";
    const std::string deflated_bundle_magic = "UNITYFS_DEFLATED_BUNDLE_TEST_PAYLOAD";
    const std::string prefix = "shinobu-v3/";
    const auto zip_path = temp_root / "shinobu-v3.zip";
    WriteTestZip(zip_path, {
        {prefix + "character.json", BytesOf(pkg3.dump()), true},
        {prefix + "assets/assets.json", BytesOf(manifest4.dump()), true},
        {prefix + "assets/skeleton.json", BytesOf(skeleton.dump()), true},
        {prefix + "assets/components.json", BytesOf(components.dump()), true},
        {prefix + "assets/materials.bin", mat_bytes, true},
        {prefix + "assets/textures/main.rgba", {255, 128, 64, 255}, true},
        {prefix + "assets/meshes/body/position.buf", BytesOfVec(std::vector<std::array<float, 3>>{{{0,0,0}}, {{1,0,0}}, {{0,1,0}}}), true},
        {prefix + "assets/meshes/body/normal.buf", BytesOfVec(std::vector<std::array<float, 3>>(3, {0,0,1})), true},
        {prefix + "assets/meshes/body/tangent.buf", BytesOfVec(std::vector<std::array<float, 4>>(3, {1,0,0,1})), true},
        {prefix + "assets/meshes/body/color.buf", BytesOfVec(std::vector<std::array<std::uint8_t, 4>>(3, {255,255,255,255})), true},
        {prefix + "assets/meshes/body/uv0.buf", BytesOfVec(std::vector<std::array<float, 2>>{{{0,0}}, {{1,0}}, {{0,1}}}), true},
        {prefix + "assets/meshes/body/bone-weights.buf", BytesOfVec(std::vector<BoneWeights>(3, bw)), true},
        {prefix + "assets/meshes/body/indices.buf", BytesOfVec(std::vector<std::uint16_t>{0, 1, 2}), true},
        {prefix + "assets/meshes/body/bindposes.buf", BytesOfVec(std::vector<std::array<float, 16>>{{{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}}), true},
        {prefix + "expressions/poses.json", BytesOf(poses.dump()), true},
        {prefix + "expressions/clips.bundle", BytesOf(stored_bundle_magic), false},   // ZIP_STORED -> zero-copy offset!
        {prefix + "actions/npc-actions.json", BytesOf(act2.dump()), true},
        {prefix + "actions/clips.bundle", BytesOf(deflated_bundle_magic), true}       // ZIP_DEFLATED -> temp cache fallback!
    });

    const auto loaded = ReadLocatedPackage(zip_path, "shinobu-v3");
    Check(loaded.locator.descriptor_file == std::filesystem::canonical(zip_path).u8string(), "zip locator mismatch");
    Check(loaded.inputs.model && loaded.inputs.model->independent_art.has_value(), "independent_art not built from zip");
    Check(loaded.inputs.model->independent_art->skeleton.size() == 1 &&
          loaded.inputs.model->independent_art->renderers.size() == 1 &&
          loaded.inputs.model->independent_art->face_animator_path == "Root_M/Head_M/joint_skin_GRP",
          "independent_art fields mismatch");
    Check(loaded.inputs.expression && loaded.inputs.expression_error.empty(), "zip expression profile failed");
    const auto& eg = *loaded.inputs.expression->native.external_graph;
    Check(eg.clip_bundles.size() == 2 && eg.clip_bundles[1].bundle_offset > 0 &&
          eg.clip_bundles[1].bundle_file == std::filesystem::canonical(zip_path).u8string(),
          "ZIP_STORED expression bundle did not resolve to zero-copy zip byte offset");
    // Verify the zero-copy byte offset inside the .zip actually points to stored_bundle_magic!
    {
        std::ifstream zf(zip_path, std::ios::binary);
        zf.seekg(static_cast<std::streamoff>(eg.clip_bundles[1].bundle_offset));
        std::string read_back(stored_bundle_magic.size(), '\0');
        zf.read(read_back.data(), static_cast<std::streamsize>(read_back.size()));
        Check(read_back == stored_bundle_magic, "zero-copy zip offset did not match bundle bytes");
    }
    Check(eg.eye_clips.size() == 3 && eg.eye_clips[2] == "shinobu_eye_close01",
          "archetype + package eye clips did not merge");
    Check(loaded.inputs.local_actions && loaded.inputs.local_actions_error.empty(), "zip local actions failed");
    const auto& act_start = loaded.inputs.local_actions->actions.at("attack1").start_path;
    Check(act_start.rfind("bundle://", 0) == 0 && act_start.find("|0|shinobu_attack01") != std::string::npos,
          "ZIP_DEFLATED action bundle did not resolve to temp cache bundle:// URI");
    // Verify the temp cache file contains deflated_bundle_magic!
    const auto bar = act_start.find('|', 9);
    const std::string cache_path = act_start.substr(9, bar - 9);
    {
        std::ifstream cf(std::filesystem::u8path(cache_path), std::ios::binary);
        std::string read_back((std::istreambuf_iterator<char>(cf)), {});
        Check(read_back == deflated_bundle_magic, "deflated zip bundle cache contents mismatch");
    }

    std::cout << "Independent package (Schema 3/4, CPMAT03, zip zero-copy + deflate fallback) tests passed.\n";
}
int VerifyRealPackage(const std::filesystem::path& locator, const std::filesystem::path& assets_root) {
    SetArchetypeAssetsRoot(assets_root);
    const auto loaded = ReadLocatedPackage(locator, {});
    Check(loaded.inputs.model != nullptr, "model payload missing");
    Check(loaded.inputs.model->independent_art.has_value(), "independent_art missing");
    const auto& art = *loaded.inputs.model->independent_art;
    Check(!art.skeleton.empty() && !art.renderers.empty(), "skeleton or renderers empty");
    Check(!art.avatar_bundle_file.empty(), "avatar bundle unresolved");
    Check(loaded.inputs.expression && loaded.inputs.expression_error.empty(),
          ("expression load error: " + loaded.inputs.expression_error).c_str());
    Check(loaded.inputs.local_actions && loaded.inputs.local_actions_error.empty(),
          ("local_actions load error: " + loaded.inputs.local_actions_error).c_str());

    const auto verify_unityfs = [](const std::string& file, std::uint64_t offset, const char* label) {
        std::ifstream f(std::filesystem::u8path(file), std::ios::binary);
        Check(bool(f), (std::string("cannot open bundle for ") + label).c_str());
        f.seekg(static_cast<std::streamoff>(offset));
        char magic[7]{};
        f.read(magic, 7);
        Check(std::memcmp(magic, "UnityFS", 7) == 0,
              (std::string("bundle offset does not point to UnityFS header for ") + label).c_str());
    };
    for (std::size_t i = 0; i < loaded.inputs.model->mesh_bundles.size(); ++i)
        if (const auto& mb = loaded.inputs.model->mesh_bundles[i])
            verify_unityfs(mb->file, mb->offset, loaded.inputs.model->manifest.meshes[i].renderer.c_str());
    verify_unityfs(art.avatar_bundle_file, art.avatar_bundle_offset, "archetype avatar");
    const auto& eg = *loaded.inputs.expression->native.external_graph;
    Check(eg.clip_bundles.size() >= 2, "expected archetype + package expression clip bundles");
    for (std::size_t i = 0; i < eg.clip_bundles.size(); ++i)
        verify_unityfs(eg.clip_bundles[i].bundle_file, eg.clip_bundles[i].bundle_offset, "expression clip bundle");
    for (const auto& [k, def] : loaded.inputs.local_actions->actions) {
        if (def.start_path.rfind("bundle://", 0) == 0) {
            const auto bar1 = def.start_path.find('|', 9);
            const auto bar2 = def.start_path.find('|', bar1 + 1);
            Check(bar1 != std::string::npos && bar2 != std::string::npos, "malformed bundle:// URI");
            const auto file = def.start_path.substr(9, bar1 - 9);
            const auto off = std::stoull(def.start_path.substr(bar1 + 1, bar2 - bar1 - 1));
            verify_unityfs(file, off, k.c_str());
        }
    }
    std::cout << "Verified package: " << loaded.package.id
              << " (schema=" << (loaded.package.appearance && loaded.package.appearance->independent_art ? 3 : 2)
              << ", bones=" << art.skeleton.size()
              << ", meshes=" << loaded.inputs.model->meshes.size()
              << ", textures=" << loaded.inputs.model->texture_payloads.size()
              << ", materials=" << loaded.inputs.model->materials.materials.size()
              << ", poses=" << loaded.inputs.expression->native.poses.size()
              << ", actions=" << loaded.inputs.local_actions->actions.size()
              << ", expr_bundles=" << eg.clip_bundles.size()
              << ", expr_pkg_offset=" << eg.clip_bundles.back().bundle_offset
              << ")\n";
    return 0;
}
} // namespace

void TestPoseDriversAndSettingsManifest() {
    constexpr float kPi = 3.14159265358979323846f;
    const auto axis_q = [&](float ax, float ay, float az, float deg) -> std::array<float, 4> {
        const float half = 0.5f * deg * (kPi / 180.f);
        const float s = std::sin(half);
        return {ax * s, ay * s, az * s, std::cos(half)};
    };
    const char* pd_json = R"({
      "format": "hksr.pose-drivers",
      "schema": 1,
      "twist_bones": [
        {
          "target": "Main/Root_M/Elbow_L/HKSRTwist_Elbow_L",
          "parent": "Main/Root_M/Elbow_L",
          "source": "Main/Root_M/Elbow_L/Wrist_L",
          "mode": "follow_child",
          "axis": [1, 0, 0],
          "ratio": 0.5,
          "source_rest_rotation": [0, 0, 0, 1],
          "target_rest_rotation": [0, 0, 0, 1]
        },
        {
          "target": "Main/Root_M/Hip_L/HKSRTwist_Hip_L",
          "parent": "Main/Root_M",
          "source": "Main/Root_M/Hip_L",
          "mode": "counter_parent",
          "axis": [1, 0, 0],
          "ratio": -0.5,
          "source_rest_rotation": [0, 0, 0, 1],
          "target_rest_rotation": [0, 0, 0, 1]
        }
      ],
      "follower_bones": [
        {
          "target": "Main/Root_M/Hip_L/Knee_L/HKSRBarefoot_Ankle_L",
          "parent": "Main/Root_M/Hip_L/Knee_L",
          "source": "Main/Root_M/Hip_L/Knee_L/Ankle_L",
          "ratio": 1.0,
          "source_rest_rotation": [0, 0, 0, 1],
          "target_rest_rotation": [0, 0, 0, 1]
        },
        {
          "target": "Main/Root_M/Hip_L/Knee_L/HKSRBarefoot_Ankle_L/HKSRBarefoot_Toes_L",
          "parent": "Main/Root_M/Hip_L/Knee_L/Ankle_L",
          "source": "Main/Root_M/Hip_L/Knee_L/Ankle_L/Toes_L",
          "ratio": 0.5,
          "source_rest_rotation": [0, 0, 0, 1],
          "target_rest_rotation": [0, 0, 0, 1]
        }
      ],
      "angle_blendshapes": [
        {
          "shape": "Body_blendShape.Knee_back_120_L",
          "parent": "Main/Root_M/Hip_L",
          "child": "Main/Root_M/Hip_L/Knee_L",
          "rest_direction": [1, 0, 0],
          "bend_direction": [0, 0, -1],
          "child_rest_rotation": [0, 0, 0, 1],
          "start_degrees": 20,
          "full_degrees": 120,
          "max_weight": 100
        }
      ],
      "damped_oscillators": [
        {
          "target": "Main/Root_M/Chest_M/HKSRChest_Breast_L",
          "parent": "Main/Root_M/Chest_M",
          "rest_axis": [0, 0, 1],
          "target_rest_rotation": [0, 0, 0, 1],
          "setting_id": "chest",
          "setting_min": 0,
          "setting_max": 100,
          "natural_frequency_hz": 5.8,
          "natural_frequency_hz_at_max": 3.0,
          "damping_ratio": 0.40,
          "damping_ratio_at_max": 0.20,
          "lever_length": 0.0422,
          "lever_length_at_max": 0.0792,
          "gain": 0.50,
          "gain_at_max": 0.85,
          "max_degrees": 12.0,
          "max_degrees_at_max": 26.0,
          "modifiers": [
            {
              "setting_id": "jiggle_amplitude",
              "setting_min": 0,
              "setting_pivot": 100,
              "setting_max": 200,
              "gain_scale_at_min": 0.0,
              "gain_scale_at_max": 2.0,
              "max_degrees_scale_at_min": 0.5,
              "max_degrees_scale_at_max": 1.5
            },
            {
              "setting_id": "jiggle_softness",
              "setting_min": -100,
              "setting_pivot": 0,
              "setting_max": 100,
              "frequency_scale_at_min": 1.48,
              "frequency_scale_at_max": 0.78,
              "damping_scale_at_min": 1.65,
              "damping_scale_at_max": 0.70,
              "gain_scale_at_min": 0.80,
              "gain_scale_at_max": 1.10
            }
          ]
        }
      ]
    })";
    const auto pd = ParsePoseDrivers(pd_json);
    Check(pd.twist_bones.size() == 2 && pd.follower_bones.size() == 2 && pd.angle_blendshapes.size() == 1 &&
              pd.damped_oscillators.size() == 1,
          "pose driver count");
    hksr::api::SpringPose id_pose{{0, 0, 0}, {0, 0, 0, 1}, {}};
    // 1. Rest pose -> identity twist, identity follower & 0 angle weight
    const auto q_rest = EvaluateTwistBone(pd.twist_bones[0], id_pose, id_pose);
    Check(std::abs(q_rest[0]) < 1e-5f && std::abs(q_rest[3] - 1.f) < 1e-5f, "rest twist must be identity");
    const auto q_fol_rest = EvaluateFollowerBone(pd.follower_bones[0], id_pose, id_pose);
    Check(std::abs(q_fol_rest[0]) < 1e-5f && std::abs(q_fol_rest[3] - 1.f) < 1e-5f, "rest follower must be identity");
    Check(std::abs(EvaluateAngleBlendShape(pd.angle_blendshapes[0], id_pose, id_pose)) < 1e-5f, "rest angle weight 0");
    // 1b. FollowerBone full 3D copy (ratio=1.0) and fractional slerp (ratio=0.5)
    hksr::api::SpringPose pitch40{{0, 0, 0}, axis_q(0, 0, 1, 40.f), {}};
    const auto q_fol_full = EvaluateFollowerBone(pd.follower_bones[0], id_pose, pitch40);
    const auto exp40 = axis_q(0, 0, 1, 40.f);
    Check(std::abs(q_fol_full[2] - exp40[2]) < 1e-4f && std::abs(q_fol_full[3] - exp40[3]) < 1e-4f,
          "follower ratio=1.0 must copy full 3D rotation");
    const auto q_fol_half = EvaluateFollowerBone(pd.follower_bones[1], id_pose, pitch40);
    const auto exp20 = axis_q(0, 0, 1, 20.f);
    Check(std::abs(q_fol_half[2] - exp20[2]) < 1e-4f && std::abs(q_fol_half[3] - exp20[3]) < 1e-4f,
          "follower ratio=0.5 must slerp half rotation");
    // 2. FollowChild +90 deg around X -> +45 deg around X
    hksr::api::SpringPose twist90{{0, 0, 0}, axis_q(1, 0, 0, 90.f), {}};
    const auto q_follow = EvaluateTwistBone(pd.twist_bones[0], id_pose, twist90);
    const auto exp45 = axis_q(1, 0, 0, 45.f);
    Check(std::abs(q_follow[0] - exp45[0]) < 1e-4f && std::abs(q_follow[3] - exp45[3]) < 1e-4f, "follow_child +45 deg");
    // 3. CounterParent +90 deg around X -> -45 deg around X
    const auto q_counter = EvaluateTwistBone(pd.twist_bones[1], id_pose, twist90);
    const auto exp_m45 = axis_q(1, 0, 0, -45.f);
    Check(std::abs(q_counter[0] - exp_m45[0]) < 1e-4f && std::abs(q_counter[3] - exp_m45[3]) < 1e-4f,
          "counter_parent -45 deg");
    // 4. Pure swing (90 deg around Y) -> zero twist around X
    hksr::api::SpringPose swing90{{0, 0, 0}, axis_q(0, 1, 0, 90.f), {}};
    const auto q_swing = EvaluateTwistBone(pd.twist_bones[0], id_pose, swing90);
    Check(std::abs(q_swing[0]) < 1e-4f && std::abs(q_swing[3] - 1.f) < 1e-4f, "pure swing must produce zero twist");
    // 5. Knee bend: +120 deg around Y moves +X toward -Z (bend_direction) -> weight 100
    hksr::api::SpringPose knee120{{0, 0, 0}, axis_q(0, 1, 0, 120.f), {}};
    Check(std::abs(EvaluateAngleBlendShape(pd.angle_blendshapes[0], id_pose, knee120) - 100.f) < 1e-3f,
          "knee 120 deg must yield weight 100");
    // Opposite bend (-60 deg around Y moves +X toward +Z) -> gated to 0
    hksr::api::SpringPose knee_hyper{{0, 0, 0}, axis_q(0, 1, 0, -60.f), {}};
    Check(std::abs(EvaluateAngleBlendShape(pd.angle_blendshapes[0], id_pose, knee_hyper)) < 1e-5f,
          "hyperextension must be gated to 0");
    // Pure axial twist on knee -> 0 bend
    Check(std::abs(EvaluateAngleBlendShape(pd.angle_blendshapes[0], id_pose, twist90)) < 1e-5f,
          "axial twist must produce 0 bend");

    // 5b. DampedOscillatorDriver: rest, zero constant-velocity drag, morph-modulated resonance, FPS invariance & teleport reset
    const auto& osc = pd.damped_oscillators[0];
    const auto quat_deg = [&](const std::array<float, 4>& q) -> float {
        const float w = std::clamp(std::abs(q[3]), 0.f, 1.f);
        return 2.f * std::acos(w) * (180.f / kPi);
    };
    // Rest stability
    {
        DampedOscillatorState st;
        for (int i = 0; i < 10; ++i) {
            const auto q = EvaluateDampedOscillator(osc, st, id_pose, id_pose, 1.f / 60.f, 100.f);
            Check(quat_deg(q) < 1e-4f, "stationary oscillator must stay at rest");
        }
    }
    // Zero world-drag under constant velocity
    {
        DampedOscillatorState st;
        const float dt = 1.f / 60.f;
        for (int i = 0; i < 180; ++i) {
            hksr::api::SpringPose p{{0.f, 2.f * i * dt, 0.f}, {0, 0, 0, 1}, {}};
            const auto q = EvaluateDampedOscillator(osc, st, p, p, dt, 100.f);
            if (i > 150)
                Check(quat_deg(q) < 0.05f, "constant-velocity motion must settle to zero steady-state drag");
        }
    }
    // 2.7 Hz running excitation: large chest (100%) has much larger amplitude than small chest (0%), and stays below max_degrees
    auto measure_run_peak_deg = [&](float morph_w, float fps) -> float {
        DampedOscillatorState st;
        const float dt = 1.f / fps;
        const int steps = static_cast<int>(std::round(3.0f * fps));
        float peak = 0.f;
        for (int i = 0; i < steps; ++i) {
            const float t = i * dt;
            const float y = 0.024f * std::sin(2.f * kPi * 2.7f * t);
            hksr::api::SpringPose p{{0.f, y, 0.f}, {0, 0, 0, 1}, {}};
            const auto q = EvaluateDampedOscillator(osc, st, p, p, dt, morph_w);
            if (t >= 1.5f)
                peak = (std::max)(peak, quat_deg(q));
        }
        return peak;
    };
    const float peak_small = measure_run_peak_deg(0.f, 60.f);
    const float peak_large_60 = measure_run_peak_deg(100.f, 60.f);
    const float peak_large_120 = measure_run_peak_deg(100.f, 120.f);
    Check(peak_small > 1.5f && peak_small < 8.f, "small chest 2.7 Hz running peak out of expected range");
    Check(peak_large_60 > 15.f && peak_large_60 < 26.f, "large chest 2.7 Hz running peak out of expected range");
    Check(peak_large_60 > 3.f * peak_small, "large chest must oscillate significantly more than small chest");
    Check(std::abs(peak_large_60 - peak_large_120) < 1.5f, "damped oscillator must be frame-rate invariant (60 vs 120 fps)");
    // Teleport guard (>0.5 m jump) resets cleanly to rest rotation
    {
        DampedOscillatorState st;
        const float dt = 1.f / 60.f;
        (void)EvaluateDampedOscillator(osc, st, id_pose, id_pose, dt, 100.f);
        hksr::api::SpringPose jumped{{0.f, 5.f, 0.f}, {0, 0, 0, 1}, {}};
        const auto q = EvaluateDampedOscillator(osc, st, jumped, jumped, dt, 100.f);
        Check(quat_deg(q) < 1e-4f, "teleport jump must reset oscillator cleanly to rest");
    }

    // 5c. Oscillator modifiers: pivot identity, zero-amplitude disable, small-chest boost, clothed support damping
    auto measure_run_peak_mod = [&](float morph_w, float amp_w, float soft_w) -> float {
        DampedOscillatorState st;
        const float dt = 1.f / 60.f;
        const std::array<float, 2> mods{amp_w, soft_w};
        float peak = 0.f;
        for (int i = 0; i < 180; ++i) {
            const float t = i * dt;
            const float y = 0.024f * std::sin(2.f * kPi * 2.7f * t);
            hksr::api::SpringPose p{{0.f, y, 0.f}, {0, 0, 0, 1}, {}};
            const auto q = EvaluateDampedOscillator(osc, st, p, p, dt, morph_w, mods.data(), mods.size());
            if (t >= 1.5f)
                peak = (std::max)(peak, quat_deg(q));
        }
        return peak;
    };
    const float peak_large_pivot = measure_run_peak_mod(100.f, 100.f, 0.f);
    Check(std::abs(peak_large_pivot - peak_large_60) < 1e-3f, "modifiers at pivot must match baseline exactly");
    Check(measure_run_peak_mod(100.f, 0.f, 0.f) < 1e-4f, "amplitude=0 modifier must disable oscillation");
    const float peak_small_boost = measure_run_peak_mod(0.f, 180.f, 0.f);
    Check(peak_small_boost > 1.5f * peak_small, "amplitude=180 must boost small chest oscillation");
    const float peak_large_clothed = measure_run_peak_mod(100.f, 100.f, -100.f);
    Check(peak_large_clothed < 0.5f * peak_large_pivot, "softness=-100 (support) must reduce large chest bounce");

    // 6. Manifest with bundle meshes + pose_drivers + unified settings (toggle, slider, choice) + legacy fallback
    const char* manifest_json = R"({
      "format": "hksr.model-assets",
      "schema": 4,
      "material_source": "package",
      "materials": "materials.bin",
      "pose_drivers": "pose-drivers.json",
      "settings": [
        {"id": "skirt", "kind": "toggle", "label": "裙子", "group": "服装", "default": true,
         "renderers": ["Skirt"], "off_renderers": ["PropA"], "shoes_type": "heel", "off_shoes_type": "barefoot"},
        {"id": "style", "kind": "choice", "label": "样式", "group": "服装", "default": "b", "options": [
          {"id": "a", "label": "样式A", "renderers": ["PropA"], "shoes_type": "flat"},
          {"id": "b", "label": "样式B", "renderers": ["PropB"]},
          {"id": "none", "label": "隐藏"}
        ]},
        {"id": "chest", "kind": "slider", "label": "Chest", "group": "体型", "min": -100, "max": 100, "default": -25,
         "blendshape": {"positive": "Morph.Chest_Large", "negative": "Morph.Chest_Small"}},
        {"id": "belly", "kind": "slider", "label": "Belly", "group": "体型", "min": 0, "max": 100, "default": 0,
         "blendshape": {"positive": "Morph.Belly"}},
        {"id": "jiggle_amplitude", "kind": "slider", "label": "乳摇幅度", "group": "物理",
         "description": "0=关闭，100=默认", "min": 0, "max": 200, "default": 100},
        {"id": "jiggle_softness", "kind": "slider", "label": "乳摇柔软度", "group": "物理",
         "description": "-100=紧致支撑，0=裸身，+100=偏软Q弹", "min": -100, "max": 100, "default": 0}
      ],
      "meshes": [
        {
          "renderer": "Body",
          "bundle": "meshes/0-Body.bundle",
          "bundle_asset": "Body_Mesh",
          "vertex_count": 3,
          "index_count": 3,
          "bone_paths": ["Main/Root_M"],
          "submeshes": [3]
        },
        {
          "renderer": "Skirt",
          "visibility_label": "LegacySkirtShouldNotDuplicate",
          "bundle": "meshes/1-Skirt.bundle",
          "bundle_asset": "Skirt_Mesh",
          "vertex_count": 3,
          "index_count": 3,
          "bone_paths": ["Main/Root_M"],
          "submeshes": [3]
        },
        {
          "renderer": "PropA",
          "bundle": "meshes/2-PropA.bundle",
          "bundle_asset": "PropA_Mesh",
          "vertex_count": 3,
          "index_count": 3,
          "bone_paths": ["Main/Root_M"],
          "submeshes": [3]
        },
        {
          "renderer": "PropB",
          "bundle": "meshes/3-PropB.bundle",
          "bundle_asset": "PropB_Mesh",
          "vertex_count": 3,
          "index_count": 3,
          "bone_paths": ["Main/Root_M"],
          "submeshes": [3]
        },
        {
          "renderer": "LegacyAccessory",
          "visibility_label": "Legacy Accessory",
          "bundle": "meshes/4-Acc.bundle",
          "bundle_asset": "Acc_Mesh",
          "vertex_count": 3,
          "index_count": 3,
          "bone_paths": ["Main/Root_M"],
          "submeshes": [3]
        }
      ]
    })";
    std::vector<std::string> ignored_fields;
    const auto m = ParseAssetManifest(manifest_json, &ignored_fields);
    Check(ignored_fields.empty(), "no unknown fields for off_renderers/shoes_type manifest");
    Check(m.pose_drivers_file == "pose-drivers.json", "pose_drivers_file parsed");
    // 1 synthesized legacy toggle ("LegacyAccessory") + 6 explicit settings (Skirt not duplicated)
    Check(m.settings.size() == 7, "settings count with legacy synthesis and dedup");
    Check(m.settings[0].id == "LegacyAccessory" && m.settings[0].kind == PackageSettingKind::Toggle &&
              m.settings[0].renderers == std::vector<std::string>({"LegacyAccessory"}),
          "legacy visibility_label synthesized");
    Check(m.settings[1].id == "skirt" && m.settings[1].kind == PackageSettingKind::Toggle &&
              m.settings[1].group == "服装" && m.settings[1].renderers == std::vector<std::string>({"Skirt"}) &&
              m.settings[1].off_renderers == std::vector<std::string>({"PropA"}) &&
              m.settings[1].shoes_type == "heel" && m.settings[1].off_shoes_type == "barefoot",
          "toggle setting parsed with off_renderers and shoes_type");
    Check(m.settings[2].id == "style" && m.settings[2].kind == PackageSettingKind::Choice &&
              m.settings[2].default_choice == "b" && m.settings[2].options.size() == 3 &&
              m.settings[2].options[0].shoes_type == "flat" && m.settings[2].options[2].renderers.empty(),
          "choice setting parsed with option shoes_type");
    Check(m.settings[3].id == "chest" && m.settings[3].kind == PackageSettingKind::Slider &&
              m.settings[3].default_slider == -25.f && m.settings[3].blendshape.positive == "Morph.Chest_Large" &&
              m.settings[3].blendshape.negative == "Morph.Chest_Small",
          "bipolar blendshape slider parsed");
    Check(m.settings[5].blendshape.positive.empty() && m.settings[5].default_slider == 100.f &&
              !m.settings[5].description.empty(),
          "pure parameter slider parsed");
    Check(m.settings[6].blendshape.positive.empty() && m.settings[6].min_value == -100.f &&
              m.settings[6].max_value == 100.f,
          "bipolar pure parameter slider parsed");
    Check(m.meshes.size() == 5 && m.meshes[0].bundle_file == "meshes/0-Body.bundle" &&
              m.meshes[0].bundle_asset == "Body_Mesh" && m.meshes[0].directory.empty(),
          "bundle mesh parsed");
    // Numeric projection across Toggle / Slider / Choice
    PackageSettingState st_toggle{"t", "T", "", "", PackageSettingKind::Toggle, true, true};
    Check(PackageSettingNumericValue(st_toggle) == 1.f, "toggle true -> 1");
    st_toggle.value = false;
    Check(PackageSettingNumericValue(st_toggle) == 0.f, "toggle false -> 0");
    PackageSettingState st_choice{"c", "C", "", "", PackageSettingKind::Choice, std::string("b"), std::string("a"),
                                  0.f, 0.f, {{"a", "A"}, {"b", "B"}, {"c", "C"}}};
    Check(PackageSettingNumericValue(st_choice) == 1.f, "choice option index projection");
    // Reject invalid settings (unknown renderer, invalid choice default)
    auto expect_throw = [](const char* bad_json, const char* msg) {
        bool threw = false;
        try {
            (void)ParseAssetManifest(bad_json);
        } catch (const std::exception&) {
            threw = true;
        }
        Check(threw, msg);
    };
    expect_throw(R"({"format":"hksr.model-assets","schema":4,"material_source":"package","materials":"m.bin",
      "settings":[{"id":"x","kind":"toggle","renderers":["MissingMesh"]}],
      "meshes":[{"renderer":"Body","bundle":"b.bundle","bundle_asset":"B","vertex_count":3,"index_count":3,"bone_paths":["R"],"submeshes":[3]}]})",
                 "must reject setting referencing undeclared renderer");
    expect_throw(R"({"format":"hksr.model-assets","schema":4,"material_source":"package","materials":"m.bin",
      "settings":[{"id":"x","kind":"toggle","off_renderers":["MissingMesh"]}],
      "meshes":[{"renderer":"Body","bundle":"b.bundle","bundle_asset":"B","vertex_count":3,"index_count":3,"bone_paths":["R"],"submeshes":[3]}]})",
                 "must reject toggle referencing undeclared off_renderer");
    expect_throw(R"({"format":"hksr.model-assets","schema":4,"material_source":"package","materials":"m.bin",
      "settings":[{"id":"x","kind":"toggle","shoes_type":""}],
      "meshes":[{"renderer":"Body","bundle":"b.bundle","bundle_asset":"B","vertex_count":3,"index_count":3,"bone_paths":["R"],"submeshes":[3]}]})",
                 "must reject empty toggle shoes_type");
    expect_throw(R"({"format":"hksr.model-assets","schema":4,"material_source":"package","materials":"m.bin",
      "settings":[{"id":"x","kind":"choice","default":"nope","options":[{"id":"a"}]}],
      "meshes":[{"renderer":"Body","bundle":"b.bundle","bundle_asset":"B","vertex_count":3,"index_count":3,"bone_paths":["R"],"submeshes":[3]}]})",
                 "must reject choice with unknown default option");
}

int main(int argc, char** argv) {
    try {
        if (argc == 4 && std::string_view(argv[1]) == "--verify-package")
            return VerifyRealPackage(std::filesystem::u8path(argv[2]), std::filesystem::u8path(argv[3]));
        Run();
        TestPoseDriversAndSettingsManifest();
    } catch (const std::exception& e) {
        std::cerr << "IndependentPackageTests failed: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
