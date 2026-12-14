#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <hksr/framework/assets/ArchetypeAssets.hpp>
#include <hksr/framework/assets/PackageArchive.hpp>
#include "../assets/RelativePath.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;
void Need(bool value, const char *message) {
    if (!value)
        throw std::invalid_argument(message);
}
void Keys(const Json &value, std::initializer_list<const char *> keys) {
    Need(value.is_object(), "expression object required");
    const std::set<std::string> allowed(keys.begin(), keys.end());
    for (auto it = value.begin(); it != value.end(); ++it)
        Need(allowed.count(it.key()) != 0, "unknown expression field");
}
std::string Text(const Json &value, const char *key) {
    auto out = value.at(key).get<std::string>();
    Need(!out.empty() && out.find('\0') == out.npos, "empty/invalid expression text");
    return out;
}
std::vector<std::string> StringList(const Json &value) {
    Need(value.is_array(), "expression string list must be an array");
    std::vector<std::string> out;
    for (const auto &row : value) {
        auto s = row.get<std::string>();
        Need(!s.empty() && s.find('\0') == s.npos, "empty/invalid expression clip or path");
        out.push_back(std::move(s));
    }
    return out;
}
std::vector<api::ExpressionPoseWeight> Track(const Json &value) {
    Need(value.is_array(), "expression track must be an ordered array");
    std::vector<api::ExpressionPoseWeight> out;
    for (const auto &row : value) {
        Keys(row, {"clip", "left_weight", "right_weight"});
        api::ExpressionPoseWeight item;
        item.clip = Text(row, "clip");
        item.left_weight = row.at("left_weight").get<float>();
        item.right_weight = row.at("right_weight").get<float>();
        Need(std::isfinite(item.left_weight) && std::isfinite(item.right_weight) && item.left_weight >= 0 &&
                 item.left_weight <= 1 && item.right_weight >= 0 && item.right_weight <= 1,
             "expression weights outside finite 0..1");
        out.push_back(std::move(item)); // Order, zero weights and duplicates are meaningful.
    }
    return out;
}
void AppendUnique(std::vector<std::string>& dst, const std::vector<std::string>& src) {
    for (const auto& s : src) {
        if (std::find(dst.begin(), dst.end(), s) == dst.end())
            dst.push_back(s);
    }
}
} // namespace
ExpressionProfileDescription ParseExpressionProfileDescription(std::string_view text) {
    const auto data = Json::parse(text.begin(), text.end());
    Keys(data, {"graph_asset", "graph", "poses"});
    ExpressionProfileDescription out;
    Need(data.contains("graph_asset") != data.contains("graph"), "choose one expression graph source");
    if (data.contains("graph")) {
        const auto &graph = data.at("graph");
        Need(graph.is_object(), "expression graph must be an object");
        const bool is_clip_bundle = !graph.contains("asset") &&
                                    (graph.contains("use_archetype_clips") || graph.contains("clips_bundle") ||
                                     graph.contains("brow_clips") || graph.contains("eye_clips") ||
                                     graph.contains("mouth_clips") || graph.contains("defaults") ||
                                     graph.contains("masks"));
        if (is_clip_bundle) {
            Keys(graph, {"use_archetype_clips", "clips_bundle", "animator", "face", "mask",
                         "defaults", "brow_clips", "eye_clips", "mouth_clips", "masks"});
            out.clip_bundle_graph = true;
            out.use_archetype_clips = graph.value("use_archetype_clips", true);
            if (graph.contains("clips_bundle")) {
                out.clips_bundle = Text(graph, "clips_bundle");
                detail::RelativePath(out.clips_bundle);
            }
            Need(out.use_archetype_clips || !out.clips_bundle.empty(),
                 "clip-bundle expression graph requires use_archetype_clips or clips_bundle");
            if (graph.contains("animator")) {
                out.animator_path = Text(graph, "animator");
                detail::RelativePath(out.animator_path);
            }
            if (graph.contains("face")) {
                out.face_path = Text(graph, "face");
                detail::RelativePath(out.face_path);
            }
            if (graph.contains("mask")) {
                out.mask_path = Text(graph, "mask");
                detail::RelativePath(out.mask_path);
            }
            if (graph.contains("defaults")) {
                const auto& d = graph.at("defaults");
                Keys(d, {"brow", "eye", "mouth", "eye_close"});
                api::ExpressionDefaultClipNames def;
                def.brow = Text(d, "brow");
                def.eye = Text(d, "eye");
                def.mouth = Text(d, "mouth");
                if (d.contains("eye_close"))
                    def.eye_close = Text(d, "eye_close");
                out.default_clips = std::move(def);
            }
            if (graph.contains("brow_clips"))
                out.brow_clips = StringList(graph.at("brow_clips"));
            if (graph.contains("eye_clips"))
                out.eye_clips = StringList(graph.at("eye_clips"));
            if (graph.contains("mouth_clips"))
                out.mouth_clips = StringList(graph.at("mouth_clips"));
            if (graph.contains("masks")) {
                const auto& m = graph.at("masks");
                Keys(m, {"left_eye", "right_eye", "eye", "left_brow", "right_brow", "mouth"});
                api::ExpressionMaskPaths mp;
                mp.left_eye = StringList(m.at("left_eye"));
                mp.right_eye = StringList(m.at("right_eye"));
                mp.eye = StringList(m.at("eye"));
                mp.left_brow = StringList(m.at("left_brow"));
                mp.right_brow = StringList(m.at("right_brow"));
                mp.mouth = StringList(m.at("mouth"));
                out.mask_paths = std::move(mp);
            }
        } else {
            Keys(graph, {"bundle", "asset", "animator", "face", "mask"});
            api::ExternalExpressionGraph input{graph.contains("bundle") ? Text(graph, "bundle") : std::string{},
                                               Text(graph, "animator"), Text(graph, "face"),
                                               graph.contains("mask") ? Text(graph, "mask") : std::string{}};
            if (!input.bundle_file.empty())
                detail::RelativePath(input.bundle_file);
            detail::RelativePath(input.animator_path);
            detail::RelativePath(input.face_path);
            if (!input.mask_path.empty())
                detail::RelativePath(input.mask_path);
            out.graph_asset = Text(graph, "asset");
            out.external_graph = std::move(input);
        }
    } else {
        out.graph_asset = Text(data, "graph_asset");
    }
    const auto &poses = data.at("poses");
    const auto kind = Text(poses, "kind");
    if (kind == "package") {
        Keys(poses, {"kind", "file"});
        out.pose_file = Text(poses, "file");
        detail::RelativePath(out.pose_file);
    } else {
        Need(kind == "official", "unsupported expression pose source");
        Keys(poses, {"kind", "asset"});
        out.pose_source = ExpressionPoseSource::Official;
        out.pose_asset = Text(poses, "asset");
    }
    return out;
}
ExpressionProfileInput ParseExpressionPoseFile(std::string_view text) {
    const auto data = Json::parse(text.begin(), text.end());
    Keys(data, {"format", "schema", "poses"});
    Need(data.at("format") == "hksr.expression-poses" && data.at("schema") == 1,
         "unsupported expression pose file");
    Need(data.at("poses").is_array() && !data.at("poses").empty(), "expression poses required");
    ExpressionProfileInput out;
    std::set<std::string> ids;
    for (const auto &row : data.at("poses")) {
        Keys(row, {"id", "display_name", "brow", "eye", "mouth"});
        api::ExpressionPoseDefinition pose;
        pose.id = Text(row, "id");
        Need(ids.insert(pose.id).second, "duplicate expression pose id");
        pose.brow = Track(row.at("brow"));
        pose.eye = Track(row.at("eye"));
        pose.mouth = Track(row.at("mouth"));
        out.choices.push_back({pose.id, row.contains("display_name") ? Text(row, "display_name") : pose.id});
        out.native.poses.push_back(std::move(pose));
    }
    return out;
}
std::shared_ptr<const ExpressionProfileInput>
LoadExpressionProfileInput(const ExpressionProfileDescription &description,
                           const PackageArchive &archive,
                           api::ExplorationArchetype archetype,
                           const std::filesystem::path &assets_root_in) {
    auto out = std::make_shared<ExpressionProfileInput>();
    if (description.pose_source == ExpressionPoseSource::Official) {
        Need(!description.pose_asset.empty() && description.pose_file.empty(),
             "official expression asset required");
        out->native.official_talk_asset = description.pose_asset;
    } else {
        detail::RelativePath(description.pose_file);
        const auto text = archive.ReadText(description.pose_file);
        *out = ParseExpressionPoseFile(text);
    }
    if (description.clip_bundle_graph) {
        const auto assets_root = assets_root_in.empty() ? GetArchetypeAssetsRoot() : assets_root_in;
        std::optional<ArchetypeDefaults> defaults;
        if (description.use_archetype_clips || description.animator_path.empty() || description.face_path.empty() ||
            !description.mask_paths || !description.default_clips) {
            if (assets_root.empty())
                throw std::runtime_error("archetype assets root not configured for expression profile");
            defaults = LoadArchetypeDefaults(assets_root, archetype);
        }
        api::ExternalExpressionGraph graph;
        graph.animator_path = !description.animator_path.empty() ? description.animator_path
                                                                 : (defaults ? defaults->face_animator_path : std::string{});
        graph.face_path = !description.face_path.empty() ? description.face_path
                                                         : (defaults ? defaults->face_renderer_name : std::string{});
        graph.mask_path = !description.mask_path.empty() ? description.mask_path
                                                         : (defaults ? defaults->mask_renderer_name : std::string{});
        Need(!graph.animator_path.empty() && !graph.face_path.empty(),
             "clip-bundle expression graph missing animator or face renderer path");
        if (description.use_archetype_clips) {
            const auto arch_bundle = ArchetypeExpressionsBundlePath(assets_root, archetype);
            if (!std::filesystem::is_regular_file(arch_bundle))
                throw std::runtime_error("archetype expressions bundle unavailable: " + arch_bundle.u8string());
            graph.clip_bundles.push_back({arch_bundle.u8string(), 0});
        }
        if (!description.clips_bundle.empty()) {
            std::uint64_t offset = 0;
            const auto resolved = archive.ResolveBundle(description.clips_bundle, offset);
            graph.clip_bundles.push_back({resolved, offset});
        }
        Need(!graph.clip_bundles.empty(), "clip-bundle expression graph has no clip bundles");
        graph.masks = description.mask_paths ? *description.mask_paths : defaults->expression_masks;
        graph.defaults = description.default_clips ? *description.default_clips : defaults->expression_defaults;
        if (description.use_archetype_clips && defaults) {
            AppendUnique(graph.brow_clips, defaults->brow_clips);
            AppendUnique(graph.eye_clips, defaults->eye_clips);
            AppendUnique(graph.mouth_clips, defaults->mouth_clips);
        }
        AppendUnique(graph.brow_clips, description.brow_clips);
        AppendUnique(graph.eye_clips, description.eye_clips);
        AppendUnique(graph.mouth_clips, description.mouth_clips);
        out->native.external_graph = std::move(graph);
        return out;
    }
    Need(!description.graph_asset.empty(), "expression graph asset required");
    out->native.graph_asset = description.graph_asset;
    if (description.external_graph) {
        auto graph = *description.external_graph;
        if (!graph.bundle_file.empty()) {
            std::uint64_t offset = 0;
            graph.bundle_file = archive.ResolveBundle(graph.bundle_file, offset);
        }
        out->native.external_graph = std::move(graph);
    }
    return out;
}
std::shared_ptr<const ExpressionProfileInput>
LoadExpressionProfileInput(const ExpressionProfileDescription &description,
                           const std::filesystem::path &package_directory) {
    const auto archive = PackageArchive::OpenDirectory(package_directory);
    return LoadExpressionProfileInput(description, archive, api::ExplorationArchetype::Girl);
}
} // namespace hksr::framework
