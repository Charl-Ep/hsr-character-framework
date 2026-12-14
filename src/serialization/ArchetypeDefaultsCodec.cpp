#include <hksr/framework/assets/ArchetypeAssets.hpp>
#include "../assets/RelativePath.hpp"
#include <nlohmann/json.hpp>
#include <cmath>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;

void Need(bool ok, const char* msg) {
    if (!ok)
        throw std::invalid_argument(msg);
}

api::Position3 ReadVec3(const Json& j, const char* label) {
    Need(j.is_array() && j.size() == 3, label);
    api::Position3 out{j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>()};
    Need(std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z), label);
    return out;
}

api::Rotation4 ReadQuat(const Json& j, const char* label) {
    Need(j.is_array() && j.size() == 4, label);
    api::Rotation4 out{j.at(0).get<float>(), j.at(1).get<float>(), j.at(2).get<float>(), j.at(3).get<float>()};
    Need(std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z) && std::isfinite(out.w), label);
    return out;
}

std::array<float, 2> ReadVec2(const Json& j, const char* label) {
    Need(j.is_array() && j.size() == 2, label);
    std::array<float, 2> out{j.at(0).get<float>(), j.at(1).get<float>()};
    Need(std::isfinite(out[0]) && std::isfinite(out[1]), label);
    return out;
}

std::vector<api::ArtCurveKey> ReadCurve(const Json& j) {
    std::vector<api::ArtCurveKey> out;
    if (!j.is_array())
        return out;
    for (const auto& item : j) {
        api::ArtCurveKey k;
        k.time = item.at("time").get<float>();
        k.value = item.at("value").get<float>();
        k.in_tangent = item.value("in_tangent", 0.f);
        k.out_tangent = item.value("out_tangent", 0.f);
        Need(std::isfinite(k.time) && std::isfinite(k.value) && std::isfinite(k.in_tangent) &&
                 std::isfinite(k.out_tangent),
             "non-finite curve keyframe");
        out.push_back(k);
    }
    return out;
}

api::ArtLookAtSpec ParseLookAt(const Json& j) {
    api::ArtLookAtSpec out;
    out.fade_in = j.value("fade_in", out.fade_in);
    out.fade_out = j.value("fade_out", out.fade_out);
    out.speed = j.value("speed", out.speed);
    out.stop_speed = j.value("stop_speed", out.stop_speed);
    out.up_down_filter = j.value("up_down_filter", out.up_down_filter);
    out.left_right_filter = j.value("left_right_filter", out.left_right_filter);
    out.head_path = j.at("head_path").get<std::string>();
    out.left_shoulder_path = j.value("left_shoulder_path", std::string{});
    out.right_shoulder_path = j.value("right_shoulder_path", std::string{});
    out.spine_num = j.value("spine_num", out.spine_num);
    out.body_weight = j.value("body_weight", out.body_weight);
    out.head_weight = j.value("head_weight", out.head_weight);
    out.body_rot_max = j.value("body_rot_max", out.body_rot_max);
    out.head_rot_max = j.value("head_rot_max", out.head_rot_max);
    out.body_pitch_up = j.value("body_pitch_up", out.body_pitch_up);
    out.body_pitch_down = j.value("body_pitch_down", out.body_pitch_down);
    out.head_pitch = j.value("head_pitch", out.head_pitch);
    out.body_default_fwd = j.value("body_default_fwd", out.body_default_fwd);
    out.head_default_fwd = j.value("head_default_fwd", out.head_default_fwd);
    out.use_new_rot = j.value("use_new_rot", out.use_new_rot);
    out.normalize_target = j.value("normalize_target", out.normalize_target);
    if (j.contains("upright_curve"))
        out.upright_curve = ReadCurve(j.at("upright_curve"));
    if (j.contains("spine_curve"))
        out.spine_curve = ReadCurve(j.at("spine_curve"));
    out.pitch_up = j.value("pitch_up", out.pitch_up);
    out.pitch_down = j.value("pitch_down", out.pitch_down);
    out.yaw_left = j.value("yaw_left", out.yaw_left);
    out.yaw_right = j.value("yaw_right", out.yaw_right);
    return out;
}

api::ArtCapsuleOcclusionSpec ParseCapsuleOcclusion(const Json& j) {
    api::ArtCapsuleOcclusionSpec out;
    out.scale = j.value("scale", 1.0f);
    if (j.contains("capsules")) {
        Need(j.at("capsules").is_array(), "capsule_occlusion.capsules must be an array");
        for (const auto& item : j.at("capsules")) {
            api::ArtCapsuleEntry e;
            e.bone_path = item.at("bone_path").get<std::string>();
            if (item.contains("center"))
                e.center = ReadVec3(item.at("center"), "capsule center");
            if (item.contains("direction"))
                e.direction = ReadVec3(item.at("direction"), "capsule direction");
            e.length = item.value("length", e.length);
            e.radius = item.value("radius", e.radius);
            e.radius_z = item.value("radius_z", e.radius);
            out.capsules.push_back(std::move(e));
        }
    }
    return out;
}

api::ArtEmoEyeSpec ParseEmoEye(const Json& j) {
    api::ArtEmoEyeSpec out;
    out.origin_path = j.value("origin_path", std::string{});
    out.left_eye_path = j.value("left_eye_path", std::string{});
    out.right_eye_path = j.value("right_eye_path", std::string{});
    out.left_eye_end_path = j.value("left_eye_end_path", std::string{});
    out.right_eye_end_path = j.value("right_eye_end_path", std::string{});
    out.left_eye_end01_path = j.value("left_eye_end01_path", std::string{});
    out.right_eye_end01_path = j.value("right_eye_end01_path", std::string{});
    out.stop_time = j.value("stop_time", out.stop_time);
    out.blink_eye_x_rot = j.value("blink_eye_x_rot", out.blink_eye_x_rot);
    out.use_rot_z = j.value("use_rot_z", out.use_rot_z);
    if (j.contains("axis_x_range"))
        out.axis_x_range = ReadVec2(j.at("axis_x_range"), "emo_eye axis_x_range");
    if (j.contains("axis_y_range"))
        out.axis_y_range = ReadVec2(j.at("axis_y_range"), "emo_eye axis_y_range");
    if (j.contains("speed"))
        out.speed = ReadVec2(j.at("speed"), "emo_eye speed");
    if (j.contains("forward_range"))
        out.forward_range = ReadVec2(j.at("forward_range"), "emo_eye forward_range");
    return out;
}

void ApplyDefaultsObject(ArchetypeDefaults& out, const Json& data) {
    if (data.contains("face_animator_path"))
        out.face_animator_path = data.at("face_animator_path").get<std::string>();
    if (data.contains("face_renderer_name"))
        out.face_renderer_name = data.at("face_renderer_name").get<std::string>();
    if (data.contains("mask_renderer_name"))
        out.mask_renderer_name = data.at("mask_renderer_name").get<std::string>();
    if (data.contains("look_at")) {
        if (data.at("look_at").is_null())
            out.look_at.reset();
        else
            out.look_at = ParseLookAt(data.at("look_at"));
    }
    if (data.contains("capsule_occlusion")) {
        if (data.at("capsule_occlusion").is_null())
            out.capsule_occlusion.reset();
        else
            out.capsule_occlusion = ParseCapsuleOcclusion(data.at("capsule_occlusion"));
    }
    if (data.contains("emo_eye")) {
        if (data.at("emo_eye").is_null())
            out.emo_eye.reset();
        else
            out.emo_eye = ParseEmoEye(data.at("emo_eye"));
    }
    if (data.contains("expression_masks")) {
        const auto& m = data.at("expression_masks");
        if (m.contains("left_eye")) out.expression_masks.left_eye = m.at("left_eye").get<std::vector<std::string>>();
        if (m.contains("right_eye")) out.expression_masks.right_eye = m.at("right_eye").get<std::vector<std::string>>();
        if (m.contains("eye")) out.expression_masks.eye = m.at("eye").get<std::vector<std::string>>();
        if (m.contains("left_brow")) out.expression_masks.left_brow = m.at("left_brow").get<std::vector<std::string>>();
        if (m.contains("right_brow")) out.expression_masks.right_brow = m.at("right_brow").get<std::vector<std::string>>();
        if (m.contains("mouth")) out.expression_masks.mouth = m.at("mouth").get<std::vector<std::string>>();
    }
    if (data.contains("expression_defaults")) {
        const auto& d = data.at("expression_defaults");
        if (d.contains("brow")) out.expression_defaults.brow = d.at("brow").get<std::string>();
        if (d.contains("eye")) out.expression_defaults.eye = d.at("eye").get<std::string>();
        if (d.contains("mouth")) out.expression_defaults.mouth = d.at("mouth").get<std::string>();
        if (d.contains("eye_close")) out.expression_defaults.eye_close = d.at("eye_close").get<std::string>();
    }
    if (data.contains("brow_clips"))
        out.brow_clips = data.at("brow_clips").get<std::vector<std::string>>();
    if (data.contains("eye_clips"))
        out.eye_clips = data.at("eye_clips").get<std::vector<std::string>>();
    if (data.contains("mouth_clips"))
        out.mouth_clips = data.at("mouth_clips").get<std::vector<std::string>>();
}

std::mutex& RootMutex() {
    static std::mutex m;
    return m;
}
std::filesystem::path& StoredAssetsRoot() {
    static std::filesystem::path p;
    return p;
}

} // namespace

std::vector<api::ArtSkeletonNode> ParseSkeletonNodes(std::string_view text) {
    const auto data = Json::parse(text.begin(), text.end());
    Need(data.is_object() && data.at("format") == "hksr.skeleton" && data.at("schema") == 1,
         "unsupported skeleton format/schema");
    const auto& nodes = data.at("nodes");
    Need(nodes.is_array() && !nodes.empty(), "skeleton nodes array required");
    std::vector<api::ArtSkeletonNode> out;
    out.reserve(nodes.size());
    std::set<std::string> seen;
    for (const auto& item : nodes) {
        api::ArtSkeletonNode n;
        n.path = item.at("path").get<std::string>();
        detail::RelativePath(n.path);
        Need(seen.insert(n.path).second, "duplicate skeleton node path");
        if (item.contains("pos"))
            n.local_position = ReadVec3(item.at("pos"), "skeleton node pos");
        if (item.contains("rot"))
            n.local_rotation = ReadQuat(item.at("rot"), "skeleton node rot");
        if (item.contains("scale"))
            n.local_scale = ReadVec3(item.at("scale"), "skeleton node scale");
        out.push_back(std::move(n));
    }
    return out;
}

ArchetypeDefaults ParseArchetypeDefaults(std::string_view text) {
    const auto data = Json::parse(text.begin(), text.end());
    Need(data.is_object() && data.at("format") == "hksr.archetype-defaults" && data.at("schema") == 1,
         "unsupported archetype defaults format/schema");
    ArchetypeDefaults out;
    ApplyDefaultsObject(out, data);
    return out;
}

void MergeArtComponentsOverlay(ArchetypeDefaults& base, std::string_view overlay_json) {
    const auto data = Json::parse(overlay_json.begin(), overlay_json.end());
    Need(data.is_object() && data.at("format") == "hksr.art-components" && data.at("schema") == 1,
         "unsupported art components format/schema");
    ApplyDefaultsObject(base, data);
}

void SetArchetypeAssetsRoot(std::filesystem::path assets_root) {
    std::lock_guard<std::mutex> lock(RootMutex());
    StoredAssetsRoot() = std::move(assets_root);
}

std::filesystem::path GetArchetypeAssetsRoot() {
    std::lock_guard<std::mutex> lock(RootMutex());
    return StoredAssetsRoot();
}

std::filesystem::path ArchetypeAvatarBundlePath(const std::filesystem::path& assets_root,
                                                api::ExplorationArchetype archetype) {
    const std::string name = std::string(api::ExplorationArchetypeName(archetype)) + "-avatar.bundle";
    return assets_root / "archetypes" / name;
}

std::filesystem::path ArchetypeExpressionsBundlePath(const std::filesystem::path& assets_root,
                                                     api::ExplorationArchetype archetype) {
    const std::string name = std::string(api::ExplorationArchetypeName(archetype)) + "-expressions.bundle";
    return assets_root / "archetypes" / name;
}

std::filesystem::path ArchetypeDefaultsJsonPath(const std::filesystem::path& assets_root,
                                                api::ExplorationArchetype archetype) {
    const std::string name = std::string(api::ExplorationArchetypeName(archetype)) + "-defaults.json";
    return assets_root / "archetypes" / name;
}

ArchetypeDefaults LoadArchetypeDefaults(const std::filesystem::path& assets_root,
                                        api::ExplorationArchetype archetype) {
    const auto path = ArchetypeDefaultsJsonPath(assets_root, archetype);
    std::ifstream f(path, std::ios::binary);
    if (!f)
        throw std::runtime_error("archetype defaults missing: " + path.u8string());
    const std::string text((std::istreambuf_iterator<char>(f)), {});
    if (f.bad())
        throw std::runtime_error("archetype defaults read failed: " + path.u8string());
    return ParseArchetypeDefaults(text);
}

} // namespace hksr::framework
