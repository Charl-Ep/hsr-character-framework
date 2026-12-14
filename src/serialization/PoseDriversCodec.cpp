#include <hksr/framework/assets/PoseDrivers.hpp>
#include "AssetFieldDiagnostics.hpp"
#include <nlohmann/json.hpp>
#include <cmath>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;

void Need(bool ok, const char* msg) {
    if (!ok)
        throw std::invalid_argument(msg);
}

std::array<float, 3> ReadVec3(const Json& value, const char* msg) {
    Need(value.is_array() && value.size() == 3, msg);
    std::array<float, 3> out{};
    for (std::size_t i = 0; i < 3; ++i) {
        Need(value[i].is_number(), msg);
        out[i] = value[i].get<float>();
        Need(std::isfinite(out[i]), msg);
    }
    return out;
}

std::array<float, 4> ReadQuat(const Json& value, const char* msg) {
    Need(value.is_array() && value.size() == 4, msg);
    std::array<float, 4> out{};
    for (std::size_t i = 0; i < 4; ++i) {
        Need(value[i].is_number(), msg);
        out[i] = value[i].get<float>();
        Need(std::isfinite(out[i]), msg);
    }
    return out;
}
} // namespace

PoseDriverInput ParsePoseDrivers(std::string_view text, std::vector<std::string>* ignored_fields) {
    const auto data = Json::parse(text.begin(), text.end());
    Need(data.is_object(), "pose-drivers document must be an object");
    Need(data.at("format") == "hksr.pose-drivers" && data.at("schema").get<int>() == 1,
         "unsupported pose-drivers format/schema");
    detail::ReportUnknownFields(
        data, "", {"format", "schema", "twist_bones", "follower_bones", "angle_blendshapes", "damped_oscillators"},
        ignored_fields);
    PoseDriverInput out;
    if (data.contains("twist_bones")) {
        const auto& items = data.at("twist_bones");
        Need(items.is_array(), "twist_bones must be an array");
        for (const auto& item : items) {
            Need(item.is_object(), "twist_bones entry must be an object");
            detail::ReportUnknownFields(item, "twist_bones[].",
                                        {"target", "parent", "source", "mode", "axis", "ratio",
                                         "source_rest_rotation", "target_rest_rotation"},
                                        ignored_fields);
            TwistBoneDriver d;
            d.target = item.at("target").get<std::string>();
            d.parent = item.at("parent").get<std::string>();
            d.source = item.at("source").get<std::string>();
            const auto mode = item.value("mode", std::string("follow_child"));
            Need(mode == "follow_child" || mode == "counter_parent", "unsupported twist bone mode");
            d.mode = mode == "follow_child" ? TwistBoneMode::FollowChild : TwistBoneMode::CounterParent;
            if (item.contains("axis"))
                d.axis = ReadVec3(item.at("axis"), "twist_bones[].axis must be [x,y,z]");
            if (item.contains("ratio")) {
                Need(item.at("ratio").is_number(), "twist_bones[].ratio must be a number");
                d.ratio = item.at("ratio").get<float>();
            }
            if (item.contains("source_rest_rotation"))
                d.source_rest_rotation =
                    ReadQuat(item.at("source_rest_rotation"), "twist_bones[].source_rest_rotation must be [x,y,z,w]");
            if (item.contains("target_rest_rotation"))
                d.target_rest_rotation =
                    ReadQuat(item.at("target_rest_rotation"), "twist_bones[].target_rest_rotation must be [x,y,z,w]");
            out.twist_bones.push_back(std::move(d));
        }
    }
    if (data.contains("follower_bones")) {
        const auto& items = data.at("follower_bones");
        Need(items.is_array(), "follower_bones must be an array");
        for (const auto& item : items) {
            Need(item.is_object(), "follower_bones entry must be an object");
            detail::ReportUnknownFields(
                item, "follower_bones[].",
                {"target", "parent", "source", "ratio", "source_rest_rotation", "target_rest_rotation"},
                ignored_fields);
            FollowerBoneDriver d;
            d.target = item.at("target").get<std::string>();
            d.parent = item.at("parent").get<std::string>();
            d.source = item.at("source").get<std::string>();
            if (item.contains("ratio")) {
                Need(item.at("ratio").is_number(), "follower_bones[].ratio must be a number");
                d.ratio = item.at("ratio").get<float>();
            }
            if (item.contains("source_rest_rotation"))
                d.source_rest_rotation =
                    ReadQuat(item.at("source_rest_rotation"), "follower_bones[].source_rest_rotation must be [x,y,z,w]");
            if (item.contains("target_rest_rotation"))
                d.target_rest_rotation =
                    ReadQuat(item.at("target_rest_rotation"), "follower_bones[].target_rest_rotation must be [x,y,z,w]");
            out.follower_bones.push_back(std::move(d));
        }
    }
    if (data.contains("angle_blendshapes")) {
        const auto& items = data.at("angle_blendshapes");
        Need(items.is_array(), "angle_blendshapes must be an array");
        for (const auto& item : items) {
            Need(item.is_object(), "angle_blendshapes entry must be an object");
            detail::ReportUnknownFields(item, "angle_blendshapes[].",
                                        {"shape", "parent", "child", "rest_direction", "bend_direction",
                                         "child_rest_rotation", "start_degrees", "full_degrees", "max_weight"},
                                        ignored_fields);
            AngleBlendShapeDriver d;
            d.shape = item.at("shape").get<std::string>();
            d.parent = item.at("parent").get<std::string>();
            d.child = item.at("child").get<std::string>();
            if (item.contains("rest_direction"))
                d.rest_direction = ReadVec3(item.at("rest_direction"), "angle_blendshapes[].rest_direction must be [x,y,z]");
            if (item.contains("bend_direction"))
                d.bend_direction = ReadVec3(item.at("bend_direction"), "angle_blendshapes[].bend_direction must be [x,y,z]");
            if (item.contains("child_rest_rotation"))
                d.child_rest_rotation =
                    ReadQuat(item.at("child_rest_rotation"), "angle_blendshapes[].child_rest_rotation must be [x,y,z,w]");
            if (item.contains("start_degrees")) {
                Need(item.at("start_degrees").is_number(), "angle_blendshapes[].start_degrees must be a number");
                d.start_degrees = item.at("start_degrees").get<float>();
            }
            if (item.contains("full_degrees")) {
                Need(item.at("full_degrees").is_number(), "angle_blendshapes[].full_degrees must be a number");
                d.full_degrees = item.at("full_degrees").get<float>();
            }
            if (item.contains("max_weight")) {
                Need(item.at("max_weight").is_number(), "angle_blendshapes[].max_weight must be a number");
                d.max_weight = item.at("max_weight").get<float>();
            }
            out.angle_blendshapes.push_back(std::move(d));
        }
    }
    if (data.contains("damped_oscillators")) {
        const auto& items = data.at("damped_oscillators");
        Need(items.is_array(), "damped_oscillators must be an array");
        for (const auto& item : items) {
            Need(item.is_object(), "damped_oscillators entry must be an object");
            detail::ReportUnknownFields(
                item, "damped_oscillators[].",
                {"target", "parent", "rest_axis", "target_rest_rotation", "setting_id", "setting_min", "setting_max",
                 "natural_frequency_hz", "natural_frequency_hz_at_max", "damping_ratio", "damping_ratio_at_max",
                 "lever_length", "lever_length_at_max", "gain", "gain_at_max", "max_degrees", "max_degrees_at_max",
                 "modifiers"},
                ignored_fields);
            DampedOscillatorDriver d;
            d.target = item.at("target").get<std::string>();
            d.parent = item.at("parent").get<std::string>();
            if (item.contains("rest_axis"))
                d.rest_axis = ReadVec3(item.at("rest_axis"), "damped_oscillators[].rest_axis must be [x,y,z]");
            if (item.contains("target_rest_rotation"))
                d.target_rest_rotation = ReadQuat(item.at("target_rest_rotation"),
                                                  "damped_oscillators[].target_rest_rotation must be [x,y,z,w]");
            if (item.contains("setting_id")) {
                Need(item.at("setting_id").is_string(), "damped_oscillators[].setting_id must be a string");
                d.setting_id = item.at("setting_id").get<std::string>();
            }
            const auto read_num = [&](const char* key, float& dst) {
                if (item.contains(key)) {
                    Need(item.at(key).is_number(), "damped_oscillators numeric parameter must be a number");
                    dst = item.at(key).get<float>();
                }
            };
            read_num("setting_min", d.setting_min);
            read_num("setting_max", d.setting_max);
            read_num("natural_frequency_hz", d.natural_frequency_hz);
            d.natural_frequency_hz_at_max = d.natural_frequency_hz;
            read_num("natural_frequency_hz_at_max", d.natural_frequency_hz_at_max);
            read_num("damping_ratio", d.damping_ratio);
            d.damping_ratio_at_max = d.damping_ratio;
            read_num("damping_ratio_at_max", d.damping_ratio_at_max);
            read_num("lever_length", d.lever_length);
            d.lever_length_at_max = d.lever_length;
            read_num("lever_length_at_max", d.lever_length_at_max);
            read_num("gain", d.gain);
            d.gain_at_max = d.gain;
            read_num("gain_at_max", d.gain_at_max);
            read_num("max_degrees", d.max_degrees);
            d.max_degrees_at_max = d.max_degrees;
            read_num("max_degrees_at_max", d.max_degrees_at_max);
            if (item.contains("modifiers")) {
                const auto& mods = item.at("modifiers");
                Need(mods.is_array(), "damped_oscillators[].modifiers must be an array");
                for (const auto& m_item : mods) {
                    Need(m_item.is_object(), "damped_oscillators[].modifiers[] must be an object");
                    detail::ReportUnknownFields(
                        m_item, "damped_oscillators[].modifiers[].",
                        {"setting_id", "setting_min", "setting_pivot", "setting_max", "frequency_scale_at_min",
                         "frequency_scale_at_max", "damping_scale_at_min", "damping_scale_at_max",
                         "gain_scale_at_min", "gain_scale_at_max", "max_degrees_scale_at_min",
                         "max_degrees_scale_at_max"},
                        ignored_fields);
                    OscillatorModifier mod;
                    mod.setting_id = m_item.at("setting_id").get<std::string>();
                    const auto read_mod_num = [&](const char* key, float& dst) {
                        if (m_item.contains(key)) {
                            Need(m_item.at(key).is_number(), "damped_oscillators modifier parameter must be a number");
                            dst = m_item.at(key).get<float>();
                        }
                    };
                    read_mod_num("setting_min", mod.setting_min);
                    read_mod_num("setting_max", mod.setting_max);
                    mod.setting_pivot = 0.5f * (mod.setting_min + mod.setting_max);
                    read_mod_num("setting_pivot", mod.setting_pivot);
                    read_mod_num("frequency_scale_at_min", mod.frequency_scale_at_min);
                    read_mod_num("frequency_scale_at_max", mod.frequency_scale_at_max);
                    read_mod_num("damping_scale_at_min", mod.damping_scale_at_min);
                    read_mod_num("damping_scale_at_max", mod.damping_scale_at_max);
                    read_mod_num("gain_scale_at_min", mod.gain_scale_at_min);
                    read_mod_num("gain_scale_at_max", mod.gain_scale_at_max);
                    read_mod_num("max_degrees_scale_at_min", mod.max_degrees_scale_at_min);
                    read_mod_num("max_degrees_scale_at_max", mod.max_degrees_scale_at_max);
                    d.modifiers.push_back(std::move(mod));
                }
            }
            out.damped_oscillators.push_back(std::move(d));
        }
    }
    ValidatePoseDriverInput(out);
    return out;
}
} // namespace hksr::framework
