#include <hksr/framework/assets/MeshAssets.hpp>
#include "../assets/RelativePath.hpp"
#include "AssetFieldDiagnostics.hpp"
#include <nlohmann/json.hpp>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;
void Need(bool value, const char* message) {
    if (!value)
        throw std::invalid_argument(message);
}
std::uint32_t Count(const Json& value) {
    Need(value.is_number_integer(), "mesh counts must be integers");
    const auto count = value.get<std::int64_t>();
    Need(count > 0 && count <= std::numeric_limits<std::int32_t>::max(), "mesh count outside engine Int32 range");
    return static_cast<std::uint32_t>(count);
}
std::int32_t Int32(const Json& value, const char* message) {
    Need(value.is_number_integer(), message);
    const auto v = value.get<std::int64_t>();
    Need(v >= std::numeric_limits<std::int32_t>::min() && v <= std::numeric_limits<std::int32_t>::max(), message);
    return static_cast<std::int32_t>(v);
}
api::Position3 Vec3(const Json& value, const char* message) {
    Need(value.is_array() && value.size() == 3, message);
    api::Position3 out{};
    for (int i = 0; i < 3; ++i) {
        Need(value[i].is_number(), message);
        const float f = value[i].get<float>();
        Need(std::isfinite(f), message);
        if (i == 0) out.x = f;
        else if (i == 1) out.y = f;
        else out.z = f;
    }
    return out;
}
}
AssetManifest ParseAssetManifest(std::string_view text, std::vector<std::string> *ignored_fields) {
    const auto data = Json::parse(text.begin(), text.end());
    const bool current = data.at("format") == "hksr.model-assets";
    const int schema = current ? data.at("schema").get<int>() : 0;
    const bool rig_schema = current && (schema == 3 || schema == 4);
    const bool standalone_schema = current && schema == 4;
    Need(current ? (schema == 2 || schema == 3 || schema == 4)
                 : data.at("format") == "chara-placement.template-overlay-assets-v1",
         "unsupported asset format/schema");
    Need(current || (!data.contains("material_only_roles")),
         "material_only_roles requires model assets schema 2");
    Need(!standalone_schema || !data.contains("material_only_roles"),
         "model assets schema 4 forbids material_only_roles");
    detail::ReportUnknownFields(data, "", {"format", "schema", "material_source", "materials", "meshes",
                                           "material_only_roles", "secondary_motion", "pose_drivers", "settings"},
                                ignored_fields);
    AssetManifest out;
    out.standalone_materials = standalone_schema;
    if (current && data.contains("secondary_motion")) {
        Need(rig_schema, "secondary_motion requires model assets schema 3 or 4");
        out.secondary_motion_file = data.at("secondary_motion").get<std::string>();
        detail::RelativePath(out.secondary_motion_file);
    }
    if (current && data.contains("pose_drivers")) {
        Need(rig_schema, "pose_drivers requires model assets schema 3 or 4");
        out.pose_drivers_file = data.at("pose_drivers").get<std::string>();
        detail::RelativePath(out.pose_drivers_file);
    }
    const auto source = data.value("material_source", std::string("package"));
    Need(source == "package" || source == "template", "unsupported material source");
    Need(!standalone_schema || source == "package", "model assets schema 4 requires package materials");
    out.materials = source == "template" ? MaterialSource::Template : MaterialSource::Package;
    if (out.materials == MaterialSource::Package) {
        out.material_file = data.at("materials").get<std::string>();
        detail::RelativePath(out.material_file);
    }
    std::set<std::string> roles;
    const auto slots = [](const Json &input) {
        Need(input.is_array() && !input.empty(), "material slots must be a nonempty array");
        std::vector<std::uint32_t> out;
        for (const auto &value : input) {
            Need(value.is_number_integer(), "material slot must be an integer");
            const auto slot = value.get<std::int64_t>();
            Need(slot >= 0 && slot <= std::numeric_limits<std::int32_t>::max(),
                 "material slot outside Int32 range");
            out.push_back(static_cast<std::uint32_t>(slot));
        }
        return out;
    };
    for (const auto &item : data.at("meshes")) {
        detail::ReportUnknownFields(item, "meshes[].", {"renderer", "directory", "bundle", "bundle_asset",
                                                        "vertex_count", "index_count",
                                                        "uv1", "bone_paths", "submeshes", "material_template_slots",
                                                        "visibility_label", "clone_from", "parent_path",
                                                        "root_bone_path", "layer", "shadow_casting_mode",
                                                        "receive_shadows", "light_probe_usage",
                                                        "update_when_offscreen", "quality", "local_bounds"},
                                    ignored_fields);
        MeshDescription mesh;
        mesh.renderer = item.at("renderer").get<std::string>();
        Need(!mesh.renderer.empty() && roles.insert(mesh.renderer).second, "mesh renderer role missing/duplicate");
        mesh.visibility_label = item.value("visibility_label", std::string{});
        Need(mesh.visibility_label.find('\0') == std::string::npos, "mesh visibility label contains NUL");
        if (item.contains("clone_from")) {
            Need(!standalone_schema, "model assets schema 4 forbids clone_from");
            mesh.clone_from = item.at("clone_from").get<std::string>();
            Need(!mesh.clone_from.empty() && mesh.clone_from.find('\0') == std::string::npos &&
                     mesh.clone_from != mesh.renderer,
                 "invalid mesh clone_from role");
        }
        const bool has_bundle = item.contains("bundle");
        const bool has_directory = item.contains("directory");
        Need(has_bundle != has_directory, "mesh must specify exactly one of directory or bundle");
        if (has_bundle) {
            Need(rig_schema, "mesh bundle requires model assets schema 3 or 4");
            mesh.bundle_file = item.at("bundle").get<std::string>();
            detail::RelativePath(mesh.bundle_file);
            mesh.bundle_asset = item.at("bundle_asset").get<std::string>();
            Need(!mesh.bundle_asset.empty() && mesh.bundle_asset.find('\0') == std::string::npos,
                 "mesh bundle_asset invalid");
        } else {
            mesh.directory = item.at("directory").get<std::string>();
            detail::RelativePath(mesh.directory);
        }
        mesh.vertex_count = Count(item.at("vertex_count"));
        mesh.index_count = Count(item.at("index_count"));
        mesh.uv1 = item.value("uv1", false);
        mesh.bone_paths = item.at("bone_paths").get<std::vector<std::string>>();
        Need(current || !item.contains("material_template_slots"),
             "template mapping requires model assets schema 2");
        if (item.contains("material_template_slots")) {
            Need(!standalone_schema, "model assets schema 4 forbids material_template_slots");
            mesh.material_template_slots = slots(item.at("material_template_slots"));
        }
        if (standalone_schema) {
            if (item.contains("parent_path")) {
                mesh.parent_path = item.at("parent_path").get<std::string>();
                Need(mesh.parent_path.find('\0') == std::string::npos, "mesh parent_path contains NUL");
            }
            if (item.contains("root_bone_path")) {
                mesh.root_bone_path = item.at("root_bone_path").get<std::string>();
                Need(!mesh.root_bone_path.empty() && mesh.root_bone_path.find('\0') == std::string::npos,
                     "mesh root_bone_path invalid");
            }
            if (item.contains("layer"))
                mesh.layer = Int32(item.at("layer"), "mesh layer must be Int32");
            if (item.contains("shadow_casting_mode"))
                mesh.shadow_casting_mode = Int32(item.at("shadow_casting_mode"), "mesh shadow_casting_mode must be Int32");
            if (item.contains("receive_shadows")) {
                Need(item.at("receive_shadows").is_boolean(), "mesh receive_shadows must be boolean");
                mesh.receive_shadows = item.at("receive_shadows").get<bool>();
            }
            if (item.contains("light_probe_usage"))
                mesh.light_probe_usage = Int32(item.at("light_probe_usage"), "mesh light_probe_usage must be Int32");
            if (item.contains("update_when_offscreen")) {
                Need(item.at("update_when_offscreen").is_boolean(), "mesh update_when_offscreen must be boolean");
                mesh.update_when_offscreen = item.at("update_when_offscreen").get<bool>();
            }
            if (item.contains("quality"))
                mesh.quality = Int32(item.at("quality"), "mesh quality must be Int32");
            if (item.contains("local_bounds")) {
                const auto& bounds = item.at("local_bounds");
                Need(bounds.is_object(), "mesh local_bounds must be an object");
                detail::ReportUnknownFields(bounds, "meshes[].local_bounds.", {"center", "extents"}, ignored_fields);
                mesh.has_local_bounds = true;
                mesh.bounds_center = Vec3(bounds.at("center"), "mesh local_bounds.center must be [x,y,z]");
                mesh.bounds_extents = Vec3(bounds.at("extents"), "mesh local_bounds.extents must be [x,y,z]");
            }
        }
        Need(!mesh.bone_paths.empty() &&
                 mesh.bone_paths.size() <= static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()),
             "mesh bone palette range");
        std::uint32_t first = 0;
        for (const auto& size : item.at("submeshes")) {
            const auto count = Count(size);
            Need(count % 3 == 0 && count <= mesh.index_count - first, "submesh triangle range");
            mesh.submeshes.push_back({first, count});
            first += count;
        }
        Need(first == mesh.index_count, "submesh ranges must cover supplied indices");
        out.meshes.push_back(std::move(mesh));
    }
    if (current && data.contains("material_only_roles"))
        for (const auto &item : data.at("material_only_roles")) {
            detail::ReportUnknownFields(item, "material_only_roles[].", {"renderer", "slots"}, ignored_fields);
            out.material_only_roles.push_back(
                {item.at("renderer").get<std::string>(), slots(item.at("slots"))});
        }
    std::vector<PackageSettingDescription> explicit_settings;
    std::set<std::string> setting_ids;
    std::set<std::string> controlled_renderers;
    if (data.contains("settings")) {
        Need(current, "settings requires hksr.model-assets");
        const auto& settings = data.at("settings");
        Need(settings.is_array(), "settings must be an array");
        auto read_renderers = [&](const Json& arr) {
            Need(arr.is_array(), "setting renderers must be an array");
            std::vector<std::string> list;
            std::set<std::string> seen;
            for (const auto& entry : arr) {
                Need(entry.is_string(), "setting renderer must be a string");
                auto name = entry.get<std::string>();
                Need(!name.empty() && name.find('\0') == std::string::npos && roles.count(name) != 0,
                     "setting renderer must match a declared mesh renderer");
                Need(seen.insert(name).second, "duplicate renderer in setting");
                controlled_renderers.insert(name);
                list.push_back(std::move(name));
            }
            return list;
        };
        for (const auto& item : settings) {
            Need(item.is_object(), "settings entry must be an object");
            PackageSettingDescription s;
            Need(item.at("id").is_string(), "setting id must be a string");
            s.id = item.at("id").get<std::string>();
            Need(!s.id.empty() && s.id.find('\0') == std::string::npos && setting_ids.insert(s.id).second,
                 "setting id invalid or duplicate");
            Need(item.at("kind").is_string(), "setting kind must be a string");
            const auto kind = item.at("kind").get<std::string>();
            if (item.contains("label")) {
                Need(item.at("label").is_string(), "setting label must be a string");
                s.label = item.at("label").get<std::string>();
            } else {
                s.label = s.id;
            }
            Need(!s.label.empty() && s.label.find('\0') == std::string::npos, "setting label invalid");
            if (item.contains("group")) {
                Need(item.at("group").is_string(), "setting group must be a string");
                s.group = item.at("group").get<std::string>();
                Need(s.group.find('\0') == std::string::npos, "setting group invalid");
            }
            if (item.contains("description")) {
                Need(item.at("description").is_string(), "setting description must be a string");
                s.description = item.at("description").get<std::string>();
                Need(s.description.find('\0') == std::string::npos, "setting description invalid");
            }
            auto read_shoes_type = [&](const auto& container, const char* key, const char* error) {
                Need(container.at(key).is_string(), error);
                auto value = container.at(key).get<std::string>();
                Need(!value.empty() && value.find('\0') == std::string::npos, error);
                return value;
            };
            if (kind == "toggle") {
                detail::ReportUnknownFields(item, "settings[].",
                                            {"id", "kind", "label", "group", "description", "default", "renderers",
                                             "off_renderers", "shoes_type", "off_shoes_type"},
                                            ignored_fields);
                s.kind = PackageSettingKind::Toggle;
                if (item.contains("default")) {
                    Need(item.at("default").is_boolean(), "toggle default must be boolean");
                    s.default_toggle = item.at("default").get<bool>();
                }
                if (item.contains("renderers"))
                    s.renderers = read_renderers(item.at("renderers"));
                if (item.contains("off_renderers"))
                    s.off_renderers = read_renderers(item.at("off_renderers"));
                if (item.contains("shoes_type"))
                    s.shoes_type = read_shoes_type(item, "shoes_type", "toggle shoes_type must be a nonempty string");
                if (item.contains("off_shoes_type"))
                    s.off_shoes_type =
                        read_shoes_type(item, "off_shoes_type", "toggle off_shoes_type must be a nonempty string");
            } else if (kind == "slider") {
                detail::ReportUnknownFields(item, "settings[].",
                                            {"id", "kind", "label", "group", "description", "min", "max", "default",
                                             "blendshape"},
                                            ignored_fields);
                s.kind = PackageSettingKind::Slider;
                if (item.contains("min")) {
                    Need(item.at("min").is_number(), "slider min must be a number");
                    s.min_value = item.at("min").get<float>();
                }
                if (item.contains("max")) {
                    Need(item.at("max").is_number(), "slider max must be a number");
                    s.max_value = item.at("max").get<float>();
                }
                if (item.contains("default")) {
                    Need(item.at("default").is_number(), "slider default must be a number");
                    s.default_slider = item.at("default").get<float>();
                } else {
                    s.default_slider = std::isfinite(s.min_value) && std::isfinite(s.max_value) &&
                                               s.min_value <= 0.f && s.max_value >= 0.f
                                           ? 0.f
                                           : s.min_value;
                }
                Need(std::isfinite(s.min_value) && std::isfinite(s.max_value) && std::isfinite(s.default_slider) &&
                         s.min_value < s.max_value && s.default_slider >= s.min_value &&
                         s.default_slider <= s.max_value,
                     "slider range/default invalid");
                if (item.contains("blendshape")) {
                    const auto& bs = item.at("blendshape");
                    Need(bs.is_object(), "slider blendshape must be an object");
                    detail::ReportUnknownFields(bs, "settings[].blendshape.", {"positive", "negative"}, ignored_fields);
                    Need(bs.at("positive").is_string(), "slider blendshape.positive must be a string");
                    s.blendshape.positive = bs.at("positive").get<std::string>();
                    Need(!s.blendshape.positive.empty() && s.blendshape.positive.find('\0') == std::string::npos,
                         "slider blendshape.positive invalid");
                    if (bs.contains("negative")) {
                        Need(bs.at("negative").is_string(), "slider blendshape.negative must be a string");
                        s.blendshape.negative = bs.at("negative").get<std::string>();
                        Need(!s.blendshape.negative.empty() && s.blendshape.negative.find('\0') == std::string::npos,
                             "slider blendshape.negative invalid");
                    }
                    Need(s.min_value >= 0.f || !s.blendshape.negative.empty(),
                         "slider with negative min and blendshape requires blendshape.negative");
                }
            } else if (kind == "choice") {
                detail::ReportUnknownFields(item, "settings[].",
                                            {"id", "kind", "label", "group", "description", "options", "default"},
                                            ignored_fields);
                s.kind = PackageSettingKind::Choice;
                const auto& options = item.at("options");
                Need(options.is_array() && !options.empty(), "choice options must be a nonempty array");
                std::set<std::string> option_ids;
                for (const auto& opt_item : options) {
                    Need(opt_item.is_object(), "choice option must be an object");
                    detail::ReportUnknownFields(opt_item, "settings[].options[].",
                                                {"id", "label", "renderers", "shoes_type"}, ignored_fields);
                    PackageSettingChoiceOption opt;
                    Need(opt_item.at("id").is_string(), "choice option id must be a string");
                    opt.id = opt_item.at("id").get<std::string>();
                    Need(!opt.id.empty() && opt.id.find('\0') == std::string::npos && option_ids.insert(opt.id).second,
                         "choice option id invalid or duplicate");
                    if (opt_item.contains("label")) {
                        Need(opt_item.at("label").is_string(), "choice option label must be a string");
                        opt.label = opt_item.at("label").get<std::string>();
                    } else {
                        opt.label = opt.id;
                    }
                    Need(!opt.label.empty() && opt.label.find('\0') == std::string::npos, "choice option label invalid");
                    if (opt_item.contains("renderers"))
                        opt.renderers = read_renderers(opt_item.at("renderers"));
                    if (opt_item.contains("shoes_type"))
                        opt.shoes_type =
                            read_shoes_type(opt_item, "shoes_type", "choice option shoes_type must be a nonempty string");
                    s.options.push_back(std::move(opt));
                }
                if (item.contains("default")) {
                    Need(item.at("default").is_string(), "choice default must be a string");
                    s.default_choice = item.at("default").get<std::string>();
                } else {
                    s.default_choice = s.options.front().id;
                }
                Need(option_ids.count(s.default_choice) != 0, "choice default must match an option id");
            } else {
                throw std::invalid_argument("unsupported setting kind");
            }
            explicit_settings.push_back(std::move(s));
        }
    }
    // Synthesize legacy toggle settings from v2.1.0 meshes[].visibility_label when not already declared in settings[].
    for (const auto& mesh : out.meshes) {
        if (mesh.visibility_label.empty())
            continue;
        if (setting_ids.count(mesh.renderer) != 0 || controlled_renderers.count(mesh.renderer) != 0)
            continue;
        PackageSettingDescription legacy;
        legacy.id = mesh.renderer;
        legacy.label = mesh.visibility_label;
        legacy.kind = PackageSettingKind::Toggle;
        legacy.default_toggle = true;
        legacy.renderers = {mesh.renderer};
        out.settings.push_back(std::move(legacy));
    }
    for (auto& s : explicit_settings)
        out.settings.push_back(std::move(s));
    MaterialSlots(out);
    return out;
}
}
