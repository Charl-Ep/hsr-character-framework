#include <hksr/framework/assets/CharacterPackage.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <stdexcept>
#include <limits>
#include <cmath>
#include <set>
#include "../assets/RelativePath.hpp"
#include <hksr/framework/expressions/ExpressionProfile.hpp>
#include <hksr/framework/character/LocalInteraction.hpp>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;
void Need(bool condition, const char* message) {
    if (!condition)
        throw std::invalid_argument(message);
}
std::string Text(const Json& row, const char* key) {
    auto value = row.at(key).get<std::string>();
    Need(!value.empty(), key);
    return value;
}
}
CharacterPackage ParseCharacterPackage(std::string_view text) {
    const auto data = Json::parse(text.begin(), text.end());
    Need(data.at("format") == "hksr.character-package", "character package format");
    const auto schema = data.at("schema");
    Need(schema == 1 || schema == 2 || schema == 3, "unsupported package schema");
    const bool modern = (schema == 2 || schema == 3);
    const bool schema3 = (schema == 3);
    Need(modern || !data.contains("action_packages"),
         "action_packages requires character package schema 2 or 3");
    Need(modern || !data.contains("actions_file"),
         "actions_file requires character package schema 2 or 3");
    if (modern)
        for (auto it = data.begin(); it != data.end(); ++it)
            Need(it.key() == "format" || it.key() == "schema" || it.key() == "id" ||
                     it.key() == "display_name" || it.key() == "source" || it.key() == "action_packages" ||
                     it.key() == "actions_file" || it.key() == "presentation" || it.key() == "local_interaction",
                 "unknown character package field");
    CharacterPackage out;
    out.id = Text(data, "id");
    out.display_name = Text(data, "display_name");
    if (data.contains("action_packages")) {
        Need(data.at("action_packages").is_array(), "action_packages must be an array");
        out.action_packages_set = true;
        std::set<std::string> ids;
        for (const auto &input : data.at("action_packages")) {
            auto id = input.get<std::string>();
            Need(!id.empty() && id.find('\0') == std::string::npos && ids.insert(id).second,
                 "invalid or duplicate action package identity");
            out.action_packages.push_back(std::move(id));
        }
    }
    if (data.contains("actions_file")) {
        out.actions_file = Text(data, "actions_file");
        detail::RelativePath(out.actions_file);
    }
    const auto &source = data.at("source");
    if (modern)
        for (auto it = source.begin(); it != source.end(); ++it)
            Need(it.key() == "kind" || it.key() == "npc_id" || it.key() == "appearance" || it.key() == "freestyle" ||
                     it.key() == "archetype" || it.key() == "carrier" || it.key() == "controller",
                 "unknown source field");
    const auto kind = Text(source, "kind");
    Need(kind == "official" || kind == "external", "unsupported source kind");
    out.source = kind == "official" ? SourceKind::Official : SourceKind::External;
    if (schema3) {
        Need(out.source == SourceKind::External, "schema 3 is for independent external character packages");
        Need(!source.contains("npc_id") && !source.contains("freestyle"),
             "schema 3 external packages cannot reference npc_id or freestyle");
        Need(source.contains("archetype"), "schema 3 external package requires source.archetype");
        out.direct_visual = DirectVisualSource{};
        out.carrier = CarrierKind::Exploration;
    } else if (source.contains("freestyle")) {
        Need(schema == 2 && out.source == SourceKind::External, "independent FreeStyle source requires external schema 2");
        Need(!source.contains("npc_id"), "freestyle and npc_id are mutually exclusive");
        const auto& style = source.at("freestyle");
        out.direct_visual = DirectVisualSource{Text(style, "character"), Text(style, "config")};
        out.carrier = CarrierKind::DirectVisual;
    } else if (schema == 2 && out.source == SourceKind::External && !source.contains("npc_id")) {
        out.direct_visual = DirectVisualSource{};
        out.carrier = CarrierKind::Exploration;
    } else {
        const auto& id = source.at("npc_id");
        Need(id.is_number_unsigned() || id.is_number_integer(), "integer NPC id required");
        const auto number = id.get<std::int64_t>();
        Need(number > 0 && number <= std::numeric_limits<std::uint32_t>::max(), "NPC id outside supported range");
        out.npc_id = static_cast<std::uint32_t>(number);
        out.carrier = CarrierKind::Inherited;
    }
    if (source.contains("carrier")) {
        Need(modern && out.source == SourceKind::External, "carrier requires external schema 2 or 3");
        const auto carrier_name = Text(source, "carrier");
        if (carrier_name == "exploration") {
            Need(!source.contains("npc_id") && !source.contains("freestyle"),
                 "exploration carrier cannot combine with npc_id or freestyle");
            out.carrier = CarrierKind::Exploration;
            if (!out.direct_visual)
                out.direct_visual = DirectVisualSource{};
        } else if (carrier_name == "direct_visual") {
            Need(!schema3, "schema 3 requires exploration carrier");
            Need(!source.contains("npc_id"), "direct_visual carrier cannot combine with npc_id");
            out.carrier = CarrierKind::DirectVisual;
            if (!out.direct_visual)
                out.direct_visual = DirectVisualSource{};
        } else {
            Need(false, "unsupported exploration carrier mode");
        }
    }
    if (source.contains("archetype")) {
        Need(modern && out.carrier == CarrierKind::Exploration,
             "archetype requires an external exploration carrier");
        const auto parsed = api::ParseExplorationArchetype(Text(source, "archetype"));
        Need(parsed.has_value(), "unsupported exploration carrier archetype");
        out.archetype = *parsed;
    }
    if (source.contains("controller")) {
        Need(modern && out.carrier == CarrierKind::Exploration,
             "controller requires an external exploration carrier");
        const auto& ctrl = source.at("controller");
        Need(ctrl.is_object(), "source.controller must be an object");
        for (auto it = ctrl.begin(); it != ctrl.end(); ++it)
            Need(it.key() == "mode" || it.key() == "bundle" || it.key() == "asset" ||
                     it.key() == "bind_common" || it.key() == "clip_overrides",
                 "unknown schema 2 source.controller field");
        api::ExplorationControllerConfig parsed_ctrl;
        if (ctrl.contains("mode")) {
            const auto mode = api::ParseExplorationControllerMode(Text(ctrl, "mode"));
            Need(mode.has_value(), "unsupported exploration controller mode");
            parsed_ctrl.mode = *mode;
        } else if (ctrl.contains("bundle")) {
            parsed_ctrl.mode = api::ExplorationControllerMode::CustomBundle;
        }
        if (parsed_ctrl.mode == api::ExplorationControllerMode::CustomBundle) {
            parsed_ctrl.bundle_file = Text(ctrl, "bundle");
            detail::RelativePath(parsed_ctrl.bundle_file);
            parsed_ctrl.asset_address = Text(ctrl, "asset");
            Need(parsed_ctrl.asset_address.find('\0') == std::string::npos, "invalid controller asset address");
        } else {
            Need(!ctrl.contains("bundle") && !ctrl.contains("asset"),
                 "controller bundle/asset is only valid in bundle mode");
        }
        if (ctrl.contains("bind_common")) {
            Need(ctrl.at("bind_common").is_boolean(), "controller bind_common must be a boolean");
            parsed_ctrl.bind_common_clips = ctrl.at("bind_common").get<bool>();
        }
        if (ctrl.contains("clip_overrides")) {
            const auto& overrides = ctrl.at("clip_overrides");
            Need(overrides.is_object(), "controller clip_overrides must be an object");
            for (auto it = overrides.begin(); it != overrides.end(); ++it) {
                Need(!it.key().empty() && it.key().find('\0') == std::string::npos,
                     "invalid controller clip_overrides slot key");
                api::ExplorationClipOverride item;
                if (it.value().is_string()) {
                    item.logical_path = it.value().get<std::string>();
                    Need(!item.logical_path.empty() && item.logical_path.find('\0') == std::string::npos,
                         "invalid controller clip override logical path");
                } else if (it.value().is_object()) {
                    for (auto vit = it.value().begin(); vit != it.value().end(); ++vit)
                        Need(vit.key() == "bundle" || vit.key() == "asset",
                             "unknown controller clip override field");
                    item.bundle_file = Text(it.value(), "bundle");
                    detail::RelativePath(item.bundle_file);
                    item.asset_address = Text(it.value(), "asset");
                    Need(item.asset_address.find('\0') == std::string::npos,
                         "invalid controller clip override asset address");
                } else {
                    Need(false, "controller clip override must be a string path or {bundle, asset} object");
                }
                parsed_ctrl.clip_overrides.emplace(it.key(), std::move(item));
            }
        }
        out.controller = std::move(parsed_ctrl);
    }
    if (data.contains("presentation")) {
        Need(modern, "presentation requires character package schema 2 or 3");
        const auto &presentation = data.at("presentation");
        Need(presentation.is_object(), "presentation must be an object");
        for (auto it = presentation.begin(); it != presentation.end(); ++it)
            Need(it.key() == "expression_profile" || it.key() == "action_transitions" || it.key() == "shoes_type" ||
                     it.key() == "foot_scale",
                 "unknown package presentation field");
        if (presentation.contains("shoes_type")) {
            Need(out.carrier == CarrierKind::Exploration, "shoes_type requires an external exploration carrier");
            auto shoes = Text(presentation, "shoes_type");
            Need(shoes.find('\0') == std::string::npos, "invalid package shoes_type");
            out.shoes_type = std::move(shoes);
        }
        if (presentation.contains("foot_scale")) {
            Need(out.carrier == CarrierKind::Exploration, "foot_scale requires an external exploration carrier");
            const auto& fs = presentation.at("foot_scale");
            Need(fs.is_array() && fs.size() == 3, "foot_scale requires three numbers");
            api::Position3 scale{fs.at(0).get<float>(), fs.at(1).get<float>(), fs.at(2).get<float>()};
            Need(std::isfinite(scale.x) && std::isfinite(scale.y) && std::isfinite(scale.z) && scale.x > 0 &&
                     scale.y > 0 && scale.z > 0,
                 "invalid package foot_scale");
            out.foot_scale = scale;
        }
        if (presentation.contains("action_transitions")) {
            const auto& policies = presentation.at("action_transitions");
            Need(policies.is_object(), "action_transitions must be an object");
            const auto implicit_package = out.ImplicitArchetypeActionPackage();
            for (auto package = policies.begin(); package != policies.end(); ++package) {
                const bool declared = std::find(out.action_packages.begin(), out.action_packages.end(),
                                                package.key()) != out.action_packages.end() ||
                                      (implicit_package && *implicit_package == package.key()) ||
                                      !out.actions_file.empty();
                Need(package.value().is_object() && declared, "transition requires a declared action package");
                for (auto action = package.value().begin(); action != package.value().end(); ++action) {
                    const NpcActionTransition policy{action.value().at("exit").get<double>(),
                                                     action.value().at("blend").get<double>()};
                    Need(std::isfinite(policy.exit_time) && policy.exit_time >= 0 && policy.exit_time <= 1 &&
                         std::isfinite(policy.blend_duration) && policy.blend_duration >= 0 &&
                         policy.blend_duration <= 1, "invalid role clip transition");
                    out.action_transitions[package.key()].emplace(action.key(), policy);
                }
            }
        }
        if (presentation.contains("expression_profile"))
            out.expression_profile = std::make_shared<const ExpressionProfileDescription>(
                ParseExpressionProfileDescription(presentation.at("expression_profile").dump()));
        Need(!out.expression_profile || source.contains("appearance"),
             "expression profile needs private appearance inputs");
    }
    if (data.contains("local_interaction")) {
        Need(modern && out.direct_visual.has_value(), "local interaction requires an independent external actor");
        out.local_interaction =
            std::make_shared<const LocalInteraction>(ParseLocalInteraction(data.at("local_interaction").dump()));
    }
    // The descriptor selects a source. It is not a hand-written action catalog.
    Need(!data.contains("animation_states") && !data.contains("battle_actions"),
         "action lists belong to source discovery, not package definitions");
    if (!source.contains("appearance")) {
        Need(out.source == SourceKind::Official, "external source needs appearance");
        return out;
    }
    const auto &input = source.at("appearance");
    Appearance appearance;
    if (schema3) {
        for (auto it = input.begin(); it != input.end(); ++it)
            Need(it.key() == "asset_directory" || it.key() == "skeleton" || it.key() == "components" ||
                     it.key() == "avatar_bundle" || it.key() == "avatar_asset" || it.key() == "body_collider",
                 "unknown schema 3 appearance field (template_prefab/art/visual_root are removed in schema 3)");
        appearance.independent_art = true;
        appearance.visual_root = AppearanceRoot::Prefab;
        appearance.shapes = ShapeData::None;
        appearance.asset_directory = Text(input, "asset_directory");
        detail::RelativePath(appearance.asset_directory);
        appearance.skeleton_file = input.contains("skeleton") ? Text(input, "skeleton") : std::string("skeleton.json");
        detail::RelativePath(appearance.skeleton_file);
        if (input.contains("components")) {
            appearance.components_file = Text(input, "components");
            detail::RelativePath(appearance.components_file);
        }
        if (input.contains("avatar_bundle")) {
            appearance.avatar_bundle = Text(input, "avatar_bundle");
            detail::RelativePath(appearance.avatar_bundle);
            if (input.contains("avatar_asset"))
                appearance.avatar_asset = Text(input, "avatar_asset");
        } else {
            Need(!input.contains("avatar_asset"), "avatar_asset requires avatar_bundle");
        }
        if (input.contains("body_collider")) {
            const auto& collider = input.at("body_collider");
            const auto& c = collider.at("center");
            Need(c.is_array() && c.size() == 3, "body_collider center requires three coordinates");
            api::VisualActorCapsule shape{{c.at(0).get<float>(), c.at(1).get<float>(), c.at(2).get<float>()},
                                          collider.at("radius").get<float>(), collider.at("height").get<float>()};
            Need(std::isfinite(shape.center.x) && std::isfinite(shape.center.y) && std::isfinite(shape.center.z) &&
                     std::isfinite(shape.radius) && std::isfinite(shape.height) && shape.radius > 0 &&
                     shape.height >= 2 * shape.radius,
                 "invalid body_collider dimensions");
            appearance.body_collider = shape;
        }
        out.appearance = std::move(appearance);
        return out;
    }
    if (schema == 2)
        for (auto it = input.begin(); it != input.end(); ++it)
            Need(it.key() == "template_prefab" || it.key() == "character_config" ||
                     it.key() == "weapon_config" || it.key() == "asset_directory" ||
                     it.key() == "blendshape" || it.key() == "visual_root" || it.key() == "body_collider" ||
                     it.key() == "art",
                 "unknown schema 2 appearance field");
    if (input.contains("art")) {
        Need(out.direct_visual && !input.contains("template_prefab"), "local Art requires an independent source");
        const auto& art = input.at("art");
        appearance.art_bundle = Text(art, "bundle");
        detail::RelativePath(appearance.art_bundle);
        appearance.template_prefab = Text(art, "asset");
        detail::RelativePath(appearance.template_prefab);
    } else
        appearance.template_prefab = Text(input, "template_prefab");
    if (!out.direct_visual || input.contains("character_config"))
        appearance.character_config = Text(input, "character_config");
    if (out.direct_visual)
        appearance.visual_root = AppearanceRoot::Prefab;
    if (input.contains("visual_root")) {
        Need(schema == 2, "visual_root requires character package schema 2");
        const auto root = input.at("visual_root").get<std::string>();
        Need(root == "prefab" || root == "unique_animator", "unsupported appearance visual_root");
        appearance.visual_root = root == "prefab" ? AppearanceRoot::Prefab : AppearanceRoot::UniqueAnimator;
    }
    appearance.weapon_config = input.value("weapon_config", std::string());
    if (input.contains("body_collider")) {
        Need(out.direct_visual.has_value(), "body_collider requires an independent actor");
        const auto& collider = input.at("body_collider");
        const auto& c = collider.at("center");
        Need(c.is_array() && c.size() == 3, "body_collider center requires three coordinates");
        api::VisualActorCapsule shape{{c.at(0).get<float>(), c.at(1).get<float>(), c.at(2).get<float>()},
                                     collider.at("radius").get<float>(), collider.at("height").get<float>()};
        Need(std::isfinite(shape.center.x) && std::isfinite(shape.center.y) && std::isfinite(shape.center.z) &&
                 std::isfinite(shape.radius) && std::isfinite(shape.height) &&
                 shape.radius > 0 && shape.height >= 2 * shape.radius, "invalid body_collider dimensions");
        appearance.body_collider = shape;
    }
    if (out.source == SourceKind::External) {
        appearance.asset_directory = Text(input, "asset_directory");
        detail::RelativePath(appearance.asset_directory);
        const auto shape = input.value("blendshape", std::string("none"));
        Need(shape == "none" || shape == "matching_template", "unsupported external BlendShape source");
        appearance.shapes = shape == "none" ? ShapeData::None : ShapeData::MatchingTemplate;
    } else {
        Need(!input.contains("asset_directory"), "official source cannot silently use external assets");
        appearance.shapes = ShapeData::MatchingTemplate;
    }
    out.appearance = std::move(appearance);
    return out;
}
}
