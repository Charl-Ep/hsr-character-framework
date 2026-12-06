#include <hksr/framework/character/FollowFormation.hpp>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;

FormationFacing ParseFacing(const std::string& raw) {
    if (raw == "match_heading")
        return FormationFacing::MatchHeading;
    if (raw == "face_target")
        return FormationFacing::FaceTarget;
    throw std::invalid_argument("unknown formation facing: " + raw);
}

Json SerializeFormation(const FollowFormation& f) {
    Json slots = Json::array();
    for (const auto& s : f.slots) {
        slots.push_back({{"x", s.lateral_x}, {"z", s.longitudinal_z}, {"yaw", s.yaw_offset_degrees}});
    }
    return {
        {"id", f.id},
        {"name", f.name},
        {"builtin", f.builtin},
        {"facing", FormationFacingName(f.facing)},
        {"rotate_on_idle_turn", f.rotate_on_idle_turn},
        {"slots", std::move(slots)},
    };
}

FollowFormation ParseFormation(const Json& item) {
    if (!item.is_object())
        throw std::invalid_argument("formation entry must be a JSON object");
    FollowFormation out;
    out.id = item.at("id").get<std::string>();
    out.name = item.at("name").get<std::string>();
    out.builtin = item.value("builtin", false);
    out.facing = ParseFacing(item.value("facing", std::string("match_heading")));
    out.rotate_on_idle_turn = item.value("rotate_on_idle_turn", false);
    const auto& slots = item.at("slots");
    if (!slots.is_array())
        throw std::invalid_argument("formation slots must be an array");
    for (const auto& s : slots) {
        if (!s.is_object())
            throw std::invalid_argument("formation slot must be a JSON object");
        out.slots.push_back(FormationSlot{
            s.at("x").get<float>(),
            s.at("z").get<float>(),
            s.value("yaw", 0.0f),
        });
    }
    ValidateFollowFormation(out);
    return out;
}
} // namespace

std::string EncodeFollowFormations(const FollowFormationLibrary& library) {
    ValidateFollowFormationLibrary(library);
    Json items = Json::array();
    for (const auto& f : library.formations)
        items.push_back(SerializeFormation(f));
    Json doc = {
        {"format", "hksr.follow-formations"},
        {"version", 1},
        {"active_formation_id", library.active_formation_id},
        {"formations", std::move(items)},
    };
    return doc.dump(2) + "\n";
}

FollowFormationLibrary DecodeFollowFormations(const std::string& json_text) {
    const auto doc = Json::parse(json_text);
    if (!doc.is_object())
        throw std::invalid_argument("formations document must be a JSON object");
    if (doc.value("format", std::string{}) != "hksr.follow-formations")
        throw std::invalid_argument("unsupported formations document format");
    if (doc.value("version", 0) != 1)
        throw std::invalid_argument("unsupported formations document version");
    FollowFormationLibrary out;
    out.active_formation_id = doc.value("active_formation_id", std::string{});
    if (doc.contains("formations")) {
        const auto& items = doc.at("formations");
        if (!items.is_array())
            throw std::invalid_argument("formations field must be an array");
        for (const auto& item : items)
            out.formations.push_back(ParseFormation(item));
    }
    return NormalizeFollowFormationLibrary(std::move(out));
}

} // namespace hksr::framework
