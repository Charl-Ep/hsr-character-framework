#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include "../assets/RelativePath.hpp"
#include <nlohmann/json.hpp>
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
} // namespace
ExpressionProfileDescription ParseExpressionProfileDescription(std::string_view text) {
    const auto data = Json::parse(text.begin(), text.end());
    Keys(data, {"graph_asset", "graph", "poses"});
    ExpressionProfileDescription out;
    Need(data.contains("graph_asset") != data.contains("graph"), "choose one expression graph source");
    if (data.contains("graph")) {
        const auto &graph = data.at("graph");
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
                           const std::filesystem::path &package_directory) {
    Need(!description.graph_asset.empty(), "expression graph asset required");
    auto out = std::make_shared<ExpressionProfileInput>();
    if (description.pose_source == ExpressionPoseSource::Official) {
        Need(!description.pose_asset.empty() && description.pose_file.empty(),
             "official expression asset required");
        out->native.official_talk_asset = description.pose_asset;
    } else {
        detail::RelativePath(description.pose_file);
        const auto root = std::filesystem::weakly_canonical(package_directory);
        const auto file =
            std::filesystem::weakly_canonical(root / std::filesystem::u8path(description.pose_file));
        detail::RelativePath(file.lexically_relative(root).generic_u8string());
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
            throw std::runtime_error("expression pose file unavailable");
        const std::string text((std::istreambuf_iterator<char>(stream)), {});
        if (stream.bad())
            throw std::runtime_error("expression pose file read failed");
        *out = ParseExpressionPoseFile(text);
    }
    out->native.graph_asset = description.graph_asset;
    if (description.external_graph) {
        auto graph = *description.external_graph;
        if (!graph.bundle_file.empty()) {
            detail::RelativePath(graph.bundle_file);
            const auto root = std::filesystem::weakly_canonical(package_directory);
            const auto bundle = std::filesystem::weakly_canonical(root / std::filesystem::u8path(graph.bundle_file));
            detail::RelativePath(bundle.lexically_relative(root).generic_u8string());
            if (!std::filesystem::is_regular_file(bundle))
                throw std::runtime_error("external expression bundle unavailable");
            graph.bundle_file = bundle.u8string();
        }
        out->native.external_graph = std::move(graph);
    }
    return out;
}
} // namespace hksr::framework
