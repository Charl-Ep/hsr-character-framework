#include <hksr/framework/assets/NpcActionPackage.hpp>
#include "../assets/RelativePath.hpp"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hksr::framework {
namespace {
using Json = nlohmann::json;
std::string Name(const Json& value) {
    auto name = value.get<std::string>();
    if (name.empty() || name.find('\0') != std::string::npos)
        throw std::invalid_argument("NPC action package needs nonempty names without NUL");
    return name;
}
void Fields(const Json& value, std::initializer_list<const char*> fields) {
    if (!value.is_object())
        throw std::invalid_argument("NPC action package record must be an object");
    for (auto it = value.begin(); it != value.end(); ++it) {
        bool found = false;
        for (const auto* field : fields)
            found = found || it.key() == field;
        if (!found)
            throw std::invalid_argument("unknown NPC action package field: " + it.key());
    }
}
double Normalized(const Json& value) {
    const auto position = value.get<double>();
    if (!std::isfinite(position) || position < 0 || position > 1)
        throw std::invalid_argument("NPC action time outside normalized clip range");
    return position;
}
void RequireCommonClipPath(const std::string& path) {
    constexpr std::string_view kCommonPrefix = "Characters/Avatar/00_Common/";
    if (path.rfind(kCommonPrefix, 0) != 0)
        throw std::invalid_argument("NPC action schema 2 forbids non-00_Common logical clip path: " + path);
}
NpcActionCue Cue(const Json& data) {
    Fields(data, {"kind", "clip", "at", "asset", "stop_on_clip_exit", "exit_fade_ms"});
    NpcActionCue cue;
    cue.asset = Name(data.at("asset"));
    const auto kind = Name(data.at("kind"));
    if (kind != "sound" && kind != "effect")
        throw std::invalid_argument("unsupported NPC action cue");
    cue.kind = kind == "sound" ? NpcCueKind::Sound : NpcCueKind::Effect;
    const auto clip = data.value("clip", std::string("start"));
    if (clip != "start" && clip != "successor")
        throw std::invalid_argument("unsupported NPC action cue clip");
    cue.successor = clip == "successor";
    cue.normalized_time = Normalized(data.at("at"));
    if (data.contains("stop_on_clip_exit"))
        cue.stop_on_clip_exit = Name(data.at("stop_on_clip_exit"));
    if (data.contains("exit_fade_ms")) {
        const auto& fade = data.at("exit_fade_ms");
        if (!fade.is_number_integer() || fade.get<std::int64_t>() < 0 || fade.get<std::int64_t>() > INT32_MAX)
            throw std::invalid_argument("invalid NPC action sound fade");
        cue.exit_fade_ms = fade.get<int>();
    }
    if ((!cue.stop_on_clip_exit.empty() || cue.exit_fade_ms) && cue.kind != NpcCueKind::Sound)
        throw std::invalid_argument("NPC effect cue does not use sound clip exit fields");
    return cue;
}

NpcActionPhase Phase(const Json& data, int schema, bool default_look_at = false) {
    const auto& body = data.at("expected_body");
    NpcActionPhase phase;
    phase.indexed_name = Name(data.at("indexed_name"));
    if (schema == 2) {
        Fields(body, {"start_path", "loop_path", "start_bundle", "start_address", "loop_bundle", "loop_address"});
        const bool has_start_path = body.contains("start_path");
        const bool has_start_bundle = body.contains("start_bundle") || body.contains("start_address");
        if (has_start_path == has_start_bundle)
            throw std::invalid_argument("NPC action schema 2 start clip requires either start_path or start_bundle+start_address");
        if (has_start_path) {
            phase.start_path = Name(body.at("start_path"));
            RequireCommonClipPath(phase.start_path);
        } else {
            phase.start_bundle = Name(body.at("start_bundle"));
            detail::RelativePath(phase.start_bundle);
            phase.start_address = Name(body.at("start_address"));
        }
        const bool has_loop_bundle = body.contains("loop_bundle") || body.contains("loop_address");
        const bool has_loop_path = body.contains("loop_path");
        if (has_loop_bundle) {
            if (has_loop_path && !body.at("loop_path").get<std::string>().empty())
                throw std::invalid_argument("NPC action schema 2 loop clip cannot set both loop_path and loop_bundle");
            phase.loop_bundle = Name(body.at("loop_bundle"));
            detail::RelativePath(phase.loop_bundle);
            phase.loop_address = Name(body.at("loop_address"));
        } else if (has_loop_path) {
            phase.loop_path = body.at("loop_path").get<std::string>();
            if (phase.loop_path.find('\0') != std::string::npos)
                throw std::invalid_argument("NPC action loop path contains NUL");
            if (!phase.loop_path.empty())
                RequireCommonClipPath(phase.loop_path);
        }
    } else {
        Fields(body, {"start_path", "loop_path"});
        phase.start_path = Name(body.at("start_path"));
        phase.loop_path = body.at("loop_path").get<std::string>();
        if (phase.loop_path.find('\0') != std::string::npos)
            throw std::invalid_argument("NPC action loop path contains NUL");
    }
    phase.look_at = default_look_at;
    if (data.contains("look_at")) {
        if (!data.at("look_at").is_boolean())
            throw std::invalid_argument("NPC action look_at must be a boolean");
        phase.look_at = data.at("look_at").get<bool>();
    }
    const bool has_successor =
        (!phase.loop_path.empty() && phase.loop_path != phase.start_path) ||
        (!phase.loop_bundle.empty() &&
         (phase.loop_bundle != phase.start_bundle || phase.loop_address != phase.start_address));
    if (data.contains("events")) {
        const auto& events = data.at("events");
        if (!events.is_array())
            throw std::invalid_argument("NPC action events must be an array");
        for (const auto& event : events) {
            auto cue = Cue(event);
            if (cue.successor && !has_successor)
                throw std::invalid_argument("NPC action successor cue has no successor clip");
            phase.cues.push_back(std::move(cue));
        }
        std::stable_sort(phase.cues.begin(), phase.cues.end(), [](const auto& left, const auto& right) {
            return left.normalized_time < right.normalized_time;
        });
    }
    return phase;
}
}
NpcActionPackage ParseNpcActionPackage(std::string_view text) {
    const auto root = Json::parse(text.begin(), text.end());
    Fields(root, {"format", "schema", "id", "display_name", "provider", "actions", "default_transition"});
    const bool valid_schema = root.at("schema").is_number_integer() &&
                              (root.at("schema") == 1 || root.at("schema") == 2);
    if (root.at("format") != "hksr.npc-action-package" || !valid_schema ||
        (root.contains("provider") && root.at("provider") != "owned-npc-freestyle"))
        throw std::invalid_argument("unsupported NPC action package format/schema/provider");
    const int schema = root.at("schema").get<int>();
    NpcActionPackage out;
    out.id = Name(root.at("id"));
    out.display_name = Name(root.at("display_name"));
    if (root.contains("default_transition")) {
        const auto& policy = root.at("default_transition");
        Fields(policy, {"exit", "blend"});
        out.default_transition = {Normalized(policy.at("exit")), Normalized(policy.at("blend"))};
    }
    const auto& actions = root.at("actions");
    if (!actions.is_object() || actions.empty())
        throw std::invalid_argument("NPC action package has no action definitions");
    for (auto it = actions.begin(); it != actions.end(); ++it) {
        Name(Json(it.key()));
        const auto& data = it.value();
        Fields(data, {"indexed_name", "display_name", "expected_body", "events", "ending", "source_names",
                      "character_package", "look_at"});
        NpcActionDefinition value;
        static_cast<NpcActionPhase&>(value) = Phase(data, schema, false);
        value.display_name = Name(data.value("display_name", Json(value.indexed_name)));
        if (data.contains("character_package"))
            value.character_package = Name(data.at("character_package"));
        if (data.contains("source_names")) {
            const auto& names = data.at("source_names");
            if (!names.is_object() || !names.contains("en"))
                throw std::invalid_argument("NPC action source names need an English fallback");
            for (auto name = names.begin(); name != names.end(); ++name)
                value.source_names.emplace(Name(Json(name.key())), Name(name.value()));
        }
        if (data.contains("ending")) {
            const auto& ending = data.at("ending");
            Fields(ending, {"indexed_name", "expected_body", "events", "look_at"});
            value.ending = Phase(ending, schema, value.look_at);
        }
        out.actions.emplace(it.key(), std::move(value));
    }
    return out;
}
}
