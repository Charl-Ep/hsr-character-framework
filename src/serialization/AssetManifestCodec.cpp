#include <hksr/framework/assets/MeshAssets.hpp>
#include "../assets/RelativePath.hpp"
#include "AssetFieldDiagnostics.hpp"
#include <nlohmann/json.hpp>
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
}
AssetManifest ParseAssetManifest(std::string_view text, std::vector<std::string> *ignored_fields) {
    const auto data = Json::parse(text.begin(), text.end());
    const bool current = data.at("format") == "hksr.model-assets";
    const bool rig_schema = current && data.at("schema") == 3;
    Need(current ? (data.at("schema") == 2 || rig_schema) : data.at("format") == "chara-placement.template-overlay-assets-v1",
         "unsupported asset format/schema");
    Need(current || (!data.contains("material_only_roles")),
         "material_only_roles requires model assets schema 2");
    detail::ReportUnknownFields(data, "", {"format", "schema", "material_source", "materials", "meshes",
                                           "material_only_roles", "secondary_motion"}, ignored_fields);
    AssetManifest out;
    if (current && data.contains("secondary_motion")) {
        Need(rig_schema, "secondary_motion requires model assets schema 3");
        out.secondary_motion_file = data.at("secondary_motion").get<std::string>();
        detail::RelativePath(out.secondary_motion_file);
    }
    const auto source = data.value("material_source", std::string("package"));
    Need(source == "package" || source == "template", "unsupported material source");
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
        detail::ReportUnknownFields(item, "meshes[].", {"renderer", "directory", "vertex_count", "index_count",
                                                        "uv1", "bone_paths", "submeshes", "material_template_slots",
                                                        "visibility_label", "clone_from"},
                                    ignored_fields);
        MeshDescription mesh;
        mesh.renderer = item.at("renderer").get<std::string>();
        Need(!mesh.renderer.empty() && roles.insert(mesh.renderer).second, "mesh renderer role missing/duplicate");
        mesh.visibility_label = item.value("visibility_label", std::string{});
        Need(mesh.visibility_label.find('\0') == std::string::npos, "mesh visibility label contains NUL");
        if (item.contains("clone_from")) {
            mesh.clone_from = item.at("clone_from").get<std::string>();
            Need(!mesh.clone_from.empty() && mesh.clone_from.find('\0') == std::string::npos &&
                     mesh.clone_from != mesh.renderer,
                 "invalid mesh clone_from role");
        }
        mesh.directory = item.at("directory").get<std::string>();
        detail::RelativePath(mesh.directory);
        mesh.vertex_count = Count(item.at("vertex_count"));
        mesh.index_count = Count(item.at("index_count"));
        mesh.uv1 = item.value("uv1", false);
        mesh.bone_paths = item.at("bone_paths").get<std::vector<std::string>>();
        Need(current || !item.contains("material_template_slots"),
             "template mapping requires model assets schema 2");
        if (item.contains("material_template_slots"))
            mesh.material_template_slots = slots(item.at("material_template_slots"));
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
    MaterialSlots(out);
    return out;
}
}
