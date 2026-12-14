#include <cmath>
#include <fstream>
#include <hksr/framework/assets/SecondaryMotionAssets.hpp>
#include "AssetFieldDiagnostics.hpp"
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;
void Need(bool ok, const char *message) {
    if (!ok)
        throw std::invalid_argument(message);
}
std::string Text(const Json &j, const char *name) {
    const auto out = j.at(name).get<std::string>();
    Need(!out.empty() && out.find('\0') == out.npos, "secondary motion text missing/invalid");
    return out;
}
float Number(const Json &j, const char *name) {
    const auto &x = j.at(name);
    Need(x.is_number(), "secondary motion number expected");
    const auto out = x.get<float>();
    Need(std::isfinite(out), "nonfinite secondary motion number");
    return out;
}
template <std::size_t N> std::array<float, N> Vector(const Json &j, const char *name) {
    const auto &a = j.at(name);
    Need(a.is_array() && a.size() == N, "secondary motion vector size invalid");
    std::array<float, N> out{};
    for (std::size_t i = 0; i < N; ++i) {
        Need(a[i].is_number(), "secondary motion vector number expected");
        out[i] = a[i].get<float>();
        Need(std::isfinite(out[i]), "nonfinite secondary motion vector");
    }
    return out;
}
bool Path(const std::string &p) {
    if (p.empty() || p.front() == '/' || p.back() == '/' || p.find('\\') != p.npos)
        return false;
    std::size_t pos = 0;
    while (pos < p.size()) {
        auto end = p.find('/', pos);
        auto part = p.substr(pos, end == p.npos ? end : end - pos);
        if (part.empty() || part == "." || part == "..")
            return false;
        if (end == p.npos)
            break;
        pos = end + 1;
    }
    return true;
}
SegmentContactInput SegmentContact(const Json& j, std::vector<std::string>* ignored_fields) {
    Need(j.is_object(), "segment contact entry must be an object");
    detail::ReportUnknownFields(j, "segment_contact.",
                                {"basis", "chains", "colliders", "bridges", "closed", "margin", "drape", "smoothing"},
                                ignored_fields);
    SegmentContactInput result;
    result.basis = Text(j, "basis");
    Need(Path(result.basis), "invalid contact basis path");
    if (const auto it = j.find("closed"); it != j.end()) {
        Need(it->is_boolean(), "segment contact closed must be boolean");
        result.closed = it->get<bool>();
    }
    if (j.contains("margin")) {
        result.margin = Number(j, "margin");
        Need(result.margin >= 0.f, "invalid contact margin");
    }
    if (j.contains("drape")) {
        result.drape = Number(j, "drape");
        Need(result.drape >= 0.f && result.drape <= 1.f, "invalid contact drape");
    }
    if (j.contains("smoothing")) {
        result.smoothing = Number(j, "smoothing");
        Need(result.smoothing >= 0.f && result.smoothing <= .98f, "invalid contact smoothing");
    }
    const auto& chains = j.at("chains");
    Need(chains.is_array(), "contact chains must be an array");
    std::set<std::string> ids;
    for (const auto& chain : chains) {
        detail::ReportUnknownFields(chain, "segment_contact.chains[].", {"id", "outward"}, ignored_fields);
        const auto id = Text(chain, "id");
        Need(ids.insert(id).second, "duplicate contact chain");
        result.chains.push_back({id, Vector<3>(chain, "outward")});
    }
    result.colliders = j.at("colliders").get<std::vector<std::string>>();
    const auto anchor = [&](const Json& a) {
        detail::ReportUnknownFields(a, "segment_contact.bridges[].anchor.", {"bone", "offset"}, ignored_fields);
        SegmentContactAnchor value{Text(a, "bone"), Vector<3>(a, "offset")};
        Need(Path(value.bone), "invalid contact anchor path");
        return value;
    };
    if (const auto it = j.find("bridges"); it != j.end()) {
        Need(it->is_array(), "contact bridges must be an array");
        for (const auto& bridge : *it) {
            detail::ReportUnknownFields(bridge, "segment_contact.bridges[].", {"first", "second", "radius"},
                                        ignored_fields);
            const auto radius = Number(bridge, "radius");
            Need(radius > 0, "invalid contact bridge radius");
            result.bridges.push_back({anchor(bridge.at("first")), anchor(bridge.at("second")), radius});
        }
    }
    const std::size_t min_chains = result.closed ? 3 : 2;
    Need(result.chains.size() >= min_chains && (!result.colliders.empty() || !result.bridges.empty()),
         "segment contact requires enough chains and at least one capsule");
    return result;
}
} // namespace
api::ArtSecondaryMotionInput ParseSecondaryMotion(std::string_view text,
                                                  std::vector<std::string> *ignored_fields,
                                                  SegmentContactAsset* segment_contact) {
    const auto j = Json::parse(text.begin(), text.end());
    detail::ReportUnknownFields(j, "", {"format", "schema", "nodes", "spring_bones", "chains", "colliders",
                                        "segment_contact"},
                                ignored_fields);
    Need(j.at("format") == "hksr.secondary-motion" && j.at("schema") == 1,
         "unsupported secondary motion format/schema");
    for (auto *name : {"nodes", "spring_bones", "chains", "colliders"})
        Need(j.at(name).is_array(), "secondary motion collections must be arrays");
    api::ArtSecondaryMotionInput out;
    std::map<std::string, std::string> parents;
    std::set<std::string> ids, colliders, chains, active;
    for (const auto &n : j.at("nodes")) {
        detail::ReportUnknownFields(n, "nodes[].", {"id", "path", "parent", "local_position", "local_rotation",
                                                    "local_scale"}, ignored_fields);
        api::SecondaryMotionNode node;
        node.id = Text(n, "id");
        node.path = Text(n, "path");
        node.parent = Text(n, "parent");
        node.position = Vector<3>(n, "local_position");
        node.rotation = Vector<4>(n, "local_rotation");
        node.scale = Vector<3>(n, "local_scale");
        Need(ids.insert(node.id).second && parents.emplace(node.path, node.parent).second &&
                 Path(node.path) && Path(node.parent),
             "node identity/path invalid or duplicate");
        const auto slash = node.path.rfind('/');
        Need(slash != node.path.npos && node.path.substr(0, slash) == node.parent,
             "node parent/path mismatch");
        float q = 0;
        for (auto v : node.rotation)
            q += v * v;
        Need(std::abs(q - 1) < .002f, "node quaternion not unit length");
        for (auto v : node.scale)
            Need(v != 0, "node scale singular");
        out.nodes.push_back(std::move(node));
    }
    for (const auto &c : j.at("colliders")) {
        detail::ReportUnknownFields(c, "colliders[].", {"id", "existing_anchor", "node", "type", "radius", "height",
                                                        "offset", "rotation_degrees"}, ignored_fields);
        api::SecondaryMotionCollider collider;
        collider.id = Text(c, "id");
        Need(colliders.insert(collider.id).second && c.contains("existing_anchor") != c.contains("node"),
             "collider identity/source invalid");
        if (c.contains("existing_anchor")) {
            collider.existing_anchor = Text(c, "existing_anchor");
            Need(Path(collider.existing_anchor), "collider anchor path invalid");
            Need(!c.contains("type") && !c.contains("radius") && !c.contains("height") && !c.contains("offset") &&
                     !c.contains("rotation_degrees"),
                 "existing collider cannot be reconfigured");
        } else {
            collider.node = Text(c, "node");
            Need(parents.count(collider.node) && c.at("type") == "capsule", "collider node/type invalid");
            collider.radius = Number(c, "radius");
            collider.height = Number(c, "height");
            Need(collider.radius > 0 && collider.height >= 0, "collider size invalid");
            collider.offset = Vector<3>(c, "offset");
            collider.rotation_degrees = Vector<3>(c, "rotation_degrees");
        }
        out.colliders.push_back(std::move(collider));
    }
    for (const auto &c : j.at("chains")) {
        detail::ReportUnknownFields(c, "chains[].", {"id", "root", "reference_profile", "table_parameters"},
                                    ignored_fields);
        api::SecondaryMotionChain chain;
        chain.id = Text(c, "id");
        chain.root = Text(c, "root");
        Need(chains.insert(chain.id).second && parents.count(chain.root), "chain identity/root invalid");
        if (c.contains("reference_profile")) {
            const auto &profile = c.at("reference_profile");
            detail::ReportUnknownFields(profile, "chains[].reference_profile.", {"template_root"}, ignored_fields);
            chain.reference_root = Text(profile, "template_root");
            Need(Path(chain.reference_root), "reference profile root invalid");
        }
        const auto &p = c.at("table_parameters");
        detail::ReportUnknownFields(p, "chains[].table_parameters.", {"root_offset_blend", "dynamic_ratio",
                                                                       "stiffness", "drag"}, ignored_fields);
        chain.root_offset_blend = Number(p, "root_offset_blend");
        chain.dynamic_ratio = Number(p, "dynamic_ratio");
        chain.stiffness = Number(p, "stiffness");
        chain.drag = Number(p, "drag");
        out.chains.push_back(std::move(chain));
    }
    for (const auto &b : j.at("spring_bones")) {
        detail::ReportUnknownFields(b, "spring_bones[].", {"node", "child", "chain", "bone_tag", "bone_axis",
                                                           "radius", "root_offset_blend", "use_each_bone_force_settings",
                                                           "stiffness", "drag", "spring_force", "dynamic_ratio",
                                                           "threshold", "colliders"}, ignored_fields);
        api::SecondaryMotionBone bone;
        bone.node = Text(b, "node");
        bone.child = Text(b, "child");
        bone.chain = Text(b, "chain");
        Need(parents.count(bone.node) && parents.count(bone.child) && parents.at(bone.child) == bone.node &&
                 chains.count(bone.chain) && active.insert(bone.node).second,
             "spring node/child/chain invalid");
        const auto tag = Text(b, "bone_tag");
        Need(tag == "hair" || tag == "cloth", "unknown spring bone tag");
        bone.tag = tag == "hair" ? api::SecondaryMotionTag::Hair : api::SecondaryMotionTag::Cloth;
        bone.axis = Vector<3>(b, "bone_axis");
        bone.force = Vector<3>(b, "spring_force");
        bone.radius = Number(b, "radius");
        Need(bone.radius >= 0, "negative spring radius");
        bone.root_offset_blend = Number(b, "root_offset_blend");
        bone.stiffness = Number(b, "stiffness");
        bone.drag = Number(b, "drag");
        bone.dynamic_ratio = Number(b, "dynamic_ratio");
        bone.threshold = Number(b, "threshold");
        bone.each_bone_force = b.at("use_each_bone_force_settings").get<bool>();
        bone.colliders = b.at("colliders").get<std::vector<std::string>>();
        for (const auto &id : bone.colliders)
            Need(colliders.count(id) != 0, "spring collider reference missing");
        float axis = 0;
        for (auto v : bone.axis)
            axis += v * v;
        Need(axis > 0, "spring axis is zero");
        out.bones.push_back(std::move(bone));
    }
    Need(!out.nodes.empty() && !out.bones.empty() && !out.chains.empty(), "secondary motion rig empty");
    for (const auto &chain : out.chains) {
        std::set<std::string> visited;
        auto next = chain.root;
        for (;;) {
            const api::SecondaryMotionBone *found = nullptr;
            for (const auto &bone : out.bones)
                if (bone.node == next)
                    found = &bone;
            if (!found)
                break;
            Need(found->chain == chain.id && visited.insert(next).second, "spring chain membership invalid");
            next = found->child;
        }
        Need(!visited.empty(), "spring chain root inactive");
        for (const auto &bone : out.bones)
            if (bone.chain == chain.id)
                Need(visited.count(bone.node) != 0, "spring chain disconnected");
    }
    if (segment_contact) {
        *segment_contact = {};
        if (const auto contact = j.find("segment_contact"); contact != j.end())
            try {
                if (contact->is_array()) {
                    Need(!contact->empty(), "segment contact array cannot be empty");
                    for (const auto& entry : *contact)
                        segment_contact->inputs.push_back(SegmentContact(entry, ignored_fields));
                } else {
                    segment_contact->inputs.push_back(SegmentContact(*contact, ignored_fields));
                }
            } catch (const std::exception& error) {
                segment_contact->inputs.clear();
                segment_contact->error = error.what();
            }
    }
    return out;
}
api::ArtSecondaryMotionInput LoadSecondaryMotion(const std::filesystem::path &file,
                                                 std::vector<std::string> *ignored_fields,
                                                 SegmentContactAsset* segment_contact) {
    std::ifstream stream(file, std::ios::binary);
    if (!stream)
        throw std::runtime_error("secondary motion file open: " + file.u8string());
    return ParseSecondaryMotion(std::string((std::istreambuf_iterator<char>(stream)), {}), ignored_fields, segment_contact);
}
} // namespace hksr::framework
