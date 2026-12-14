#include "ControlProtocolCodec.hpp"
#include "ExpressionProfileCodec.hpp"
#include "TaskControlCodec.hpp"
#include <hksr/framework/application/CharacterTasks.hpp>
#include <charconv>
#include <climits>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace hksr::framework::protocol_codec {
namespace {
Json Configured(ActionDomain domain, const std::string& state) {
    return {{"kind", "configured"}, {"domain", FormatDomain(domain)}, {"state", state}};
}
Json SerializeFollowPolicy(const FollowPolicy& p) {
    return {{"allow_teleport", p.allow_teleport},
            {"no_teleport_in_camera", p.no_teleport_in_camera},
            {"keep_across_scene_teleport", p.keep_across_scene_teleport},
            {"auto_snap_off_navmesh", p.auto_snap_off_navmesh},
            {"avoid_target", p.avoid_target}};
}
FollowPolicy ParseFollowPolicy(const Json& v, FollowPolicy base = {}) {
    RequireFields(v, {"allow_teleport", "no_teleport_in_camera", "keep_across_scene_teleport",
                      "auto_snap_off_navmesh", "avoid_target"});
    if (v.contains("allow_teleport"))
        base.allow_teleport = v.at("allow_teleport").get<bool>();
    if (v.contains("no_teleport_in_camera"))
        base.no_teleport_in_camera = v.at("no_teleport_in_camera").get<bool>();
    if (v.contains("keep_across_scene_teleport"))
        base.keep_across_scene_teleport = v.at("keep_across_scene_teleport").get<bool>();
    if (v.contains("auto_snap_off_navmesh"))
        base.auto_snap_off_navmesh = v.at("auto_snap_off_navmesh").get<bool>();
    if (v.contains("avoid_target"))
        base.avoid_target = v.at("avoid_target").get<bool>();
    return base;
}
} // namespace

std::uint64_t ParseId(const Json& value) {
    // IDs are strings on the wire. Also accept exact, safe JSON integers for
    // convenience, never a floating-point conversion or silently wrapped sign.
    if (value.is_number_unsigned()) {
        const auto n = value.get<std::uint64_t>();
        if (n <= 9007199254740991ULL)
            return n;
    } else if (value.is_number_integer()) {
        const auto n = value.get<std::int64_t>();
        if (n >= 0 && n <= 9007199254740991LL)
            return static_cast<std::uint64_t>(n);
    } else if (value.is_string()) {
        const auto text = value.get<std::string>();
        std::uint64_t out = 0;
        const auto r = std::from_chars(text.data(), text.data() + text.size(), out);
        if (r.ec == std::errc() && r.ptr == text.data() + text.size())
            return out;
    }
    throw std::invalid_argument("expected decimal ID string or safe nonnegative integer");
}

unsigned ParseU32(const Json& value) {
    const auto id = ParseId(value);
    if (id > std::numeric_limits<unsigned>::max())
        throw std::invalid_argument("ID exceeds uint32");
    return static_cast<unsigned>(id);
}

float ParseFiniteFloat(const Json& value) {
    if (!value.is_number())
        throw std::invalid_argument("expected finite number");
    const auto out = value.get<float>();
    if (!std::isfinite(out))
        throw std::invalid_argument("expected finite number");
    return out;
}

std::string ParseNonEmptyText(const Json& value) {
    if (!value.is_string())
        throw std::invalid_argument("expected string");
    auto out = value.get<std::string>();
    if (out.empty() || out.find('\0') != std::string::npos)
        throw std::invalid_argument("expected nonempty string without NUL");
    return out;
}

void RequireFields(const Json& value, std::initializer_list<const char*> names) {
    if (!value.is_object())
        throw std::invalid_argument("expected object");
    for (auto it = value.begin(); it != value.end(); ++it) {
        bool known = false;
        for (const auto* name : names)
            known = known || it.key() == name;
        if (!known)
            throw std::invalid_argument("unknown field: " + it.key());
    }
}

api::Position3 ParsePosition(const Json& value) {
    RequireFields(value, {"x", "y", "z"});
    return {ParseFiniteFloat(value.at("x")), ParseFiniteFloat(value.at("y")), ParseFiniteFloat(value.at("z"))};
}

CharacterPlacement ParsePlacement(const Json& value) {
    RequireFields(value, {"position", "rotation", "snap_to_ground"});
    CharacterPlacement out;
    if (value.contains("snap_to_ground"))
        out.snap_to_ground = value.at("snap_to_ground").get<bool>();
    out.position = ParsePosition(value.at("position"));
    const auto& q = value.at("rotation");
    RequireFields(q, {"x", "y", "z", "w"});
    out.rotation = {ParseFiniteFloat(q.at("x")), ParseFiniteFloat(q.at("y")), ParseFiniteFloat(q.at("z")),
                    ParseFiniteFloat(q.at("w"))};
    const double norm = double(out.rotation.x) * out.rotation.x + double(out.rotation.y) * out.rotation.y +
                        double(out.rotation.z) * out.rotation.z + double(out.rotation.w) * out.rotation.w;
    if (std::abs(norm - 1.0) > 0.001)
        throw std::invalid_argument("rotation must be a unit quaternion");
    return out;
}

ActionDomain ParseDomain(const Json& value) {
    const auto text = ParseNonEmptyText(value);
    if (text == "exploration")
        return ActionDomain::Exploration;
    if (text == "battle")
        return ActionDomain::Battle;
    throw std::invalid_argument("domain must be exploration or battle");
}

const char* FormatDomain(ActionDomain value) {
    return value == ActionDomain::Battle ? "battle" : "exploration";
}

Json SerializeVector(api::Position3 value) {
    return {{"x", value.x}, {"y", value.y}, {"z", value.z}};
}

Json SerializeRotation(api::Rotation4 value) {
    return {{"x", value.x}, {"y", value.y}, {"z", value.z}, {"w", value.w}};
}

Json SerializePose(CharacterPlacement value) {
    Json out = {{"position", SerializeVector(value.position)}, {"rotation", SerializeRotation(value.rotation)}};
    if (value.snap_to_ground)
        out["snap_to_ground"] = *value.snap_to_ground;
    return out;
}

Json SerializeActor(const SceneCharacterStatus& c, bool include_dev_fields) {
    static const char* looks[] = {"automatic", "disabled", "player", "instance", "point"};
    Json out = {{"id", std::to_string(c.id)},
                {"name", c.package.display_name},
                {"package", c.package.id},
                {"npc_id", std::to_string(c.package.npc_id)},
                {"avatar_id", std::to_string(c.package.avatar_id)},
                {"monster_id", std::to_string(c.package.monster_id)},
                {"skin_id", std::to_string(c.skin_id)},
                {"capabilities",
                 {{"has_exploration", c.capabilities.has_exploration},
                  {"has_battle", c.capabilities.has_battle},
                  {"default_domain", FormatDomain(c.capabilities.default_domain)},
                  {"supports_follow", c.capabilities.supports_follow},
                  {"supports_gaze", c.capabilities.supports_gaze}}},
                {"creation", std::to_string(c.creations)},
                {"revision", std::to_string(c.revision)},
                {"active_revision", std::to_string(c.active_revision)},
                {"enabled", c.enabled},
                {"active", c.active},
                {"playback_rate", c.playback_rate},
                {"playback_error", c.playback_error},
                {"creation_ready", c.creation_ready},
                {"creation_error", c.creation_error},
                {"action_packages", c.package.action_packages},
                {"action_package_errors", c.action_package_errors},
                {"npc_action_packages_revision",
                 std::to_string(c.npc_action_library ? c.npc_action_library->revision : 0)},
                {"error", c.error},
                {"deleting", c.deleting},
                {"retiring", c.retiring},
                {"pending_inputs", c.pending_inputs},
                {"scene", c.scene},
                {"placement", SerializePose(c.placement)},
                {"look",
                 {{"mode", looks[static_cast<int>(c.look.mode)]},
                  {"target", std::to_string(c.look.target)},
                  {"point", SerializeVector(c.look.point)},
                  {"max_distance", c.look.max_distance}}},
                {"look_support", FormatLookSupportCode(c.look_support)},
                {"follow",
                 {{"mode", FollowModeName(c.follow.intent.mode)},
                  {"target", std::to_string(c.follow.intent.target)},
                  {"use_global_policy", c.follow.intent.use_global_policy},
                  {"distances",
                   {{"stop", c.follow.intent.distances.stop_distance},
                    {"walk", c.follow.intent.distances.walk_distance},
                    {"run", c.follow.intent.distances.run_distance},
                    {"sprint", c.follow.intent.distances.sprint_distance},
                    {"teleport", c.follow.intent.distances.teleport_distance}}},
                  {"policy_override", SerializeFollowPolicy(c.follow.intent.policy_override)},
                  {"effective_policy", SerializeFollowPolicy(c.follow.effective_policy)},
                  {"slot_offset", {{"x", c.follow.intent.slot_offset_x}, {"z", c.follow.intent.slot_offset_z}}},
                  {"backend", FollowBackendName(c.follow.backend)},
                  {"phase", FollowPhaseName(c.follow.phase)},
                  {"gait", c.follow.gait},
                  {"attached_navigation", c.follow.attached_navigation},
                  {"on_navmesh", c.follow.on_navmesh},
                  {"formation_id", c.follow.formation_id},
                  {"assigned_slot", c.follow.assigned_slot},
                  {"notice", c.follow.notice},
                  {"error", c.follow.error}}},
                {"battle_idle_state", c.battle_idle_state},
                {"presentation_phase", c.presentation_phase}};
    if (c.expression)
        out["expression_profile"] = expression_codec::Status(*c.expression);
    out["branch_state"] = {{"phase", c.branch_state.phase}, {"values", Json::array()}};
    for (const auto& value : c.branch_state.values) {
        Json item = {{"scope", value.scope}, {"name", value.name}};
        std::visit([&](const auto& v) { item["value"] = v; }, value.value);
        out["branch_state"]["values"].push_back(std::move(item));
    }
    if (c.controls)
        out["controls"] = {{"position", SerializeVector(c.controls->live.position)},
                           {"rotation", SerializeRotation(c.controls->live.rotation)},
                           {"ready", c.controls->live.ready},
                           {"error", c.controls->live.error},
                           {"placement_pending", c.controls->placement_pending},
                           {"placement_phase", PlacementPhaseName(c.controls->placement_phase)},
                           {"gaze_phase", GazePhaseName(c.controls->gaze_phase)},
                           {"placement_error", c.controls->placement_error},
                           {"gaze_error", c.controls->gaze_error}};
    if (c.handoff)
        out["domain"] = c.handoff->ready_domain ? Json(FormatDomain(*c.handoff->ready_domain)) : Json(nullptr);
    if (c.action) {
        static const char* phases[] = {"waiting", "dispatching", "returned", "failed", "cancelled"};
        out["action"] = {{"id", std::to_string(c.action->id)},
                         {"creation", std::to_string(c.action->creation)},
                         {"phase", phases[static_cast<int>(c.action->phase)]},
                         {"detail", c.action->detail}};
    }
    if (c.playback)
        out["playback"] = {{"pending", c.playback->pending},
                           {"completion_pending", c.playback->completion_pending},
                           {"completion_note", c.playback->completion_note},
                           {"effect_note", c.playback->effect_note},
                           {"ready_note", c.playback->ready_note},
                           {"visual_note", c.playback->visual_note}};
    if (c.playback && c.playback->last)
        if (const auto* npc = std::get_if<NpcMotion>(&c.playback->last->request); npc && npc->package) {
            out["npc_action"] = {{"package", npc->package->package_id}, {"key", npc->package->action_key}};
            if (c.playback->last->resolved_npc_motion)
                out["npc_action"]["resolved_id"] = std::to_string(*c.playback->last->resolved_npc_motion);
        }
    if (c.tasks)
        out["tasks"] = {{"catalog", c.task_catalog},
                        {"revision", std::to_string(c.task_catalog_revision)},
                        {"domain", FormatDomain(c.tasks->domain)},
                        {"control", task_codec::TaskResult(c.tasks->control)}};
    if (include_dev_fields) {
        out["transient"] = c.transient;
        if (c.handoff) {
            out["handoff"] = {{"phase", static_cast<int>(c.handoff->phase)}, {"error", c.handoff->error}};
            if (c.handoff->ready_domain)
                out["handoff"]["domain"] = FormatDomain(*c.handoff->ready_domain);
        }
        if (c.playback)
            out["voice_requests"] = c.playback->voice_requests;
        if (!c.package_settings.empty()) {
            out["package_settings"] = Json::object();
            for (const auto& setting : c.package_settings)
                std::visit([&](const auto& v) { out["package_settings"][setting.id] = v; }, setting.value);
        }
        if (c.segment_contact)
            out["segment_contact"] = {{"bound", c.segment_contact->bound},
                                      {"frames", c.segment_contact->frames},
                                      {"contact_frames", c.segment_contact->contact_frames},
                                      {"error", c.segment_contact->error}};
        if (c.outfit)
            out["outfit"] = {{"avatar", c.outfit->avatar},
                             {"applicable", c.outfit->applicable},
                             {"gender", c.outfit->gender},
                             {"base_type", c.outfit->base_type},
                             {"applied", c.outfit->applied},
                             {"config_refresh_required", c.outfit->config_refresh_required},
                             {"config_refreshed", c.outfit->refresh.returned},
                             {"restore_attempted", c.outfit->restore_attempted},
                             {"closed", c.outfit->closed},
                             {"errors", c.outfit->errors}};
        if (c.interaction) {
            const auto& value = *c.interaction;
            out["local_interaction"] = {{"revision", std::to_string(value.revision)},
                                        {"nearby", value.nearby},
                                        {"conversation", value.conversation},
                                        {"text", value.text},
                                        {"choices", value.choices},
                                        {"event", value.last_event},
                                        {"error", value.error}};
        }
    }
    return out;
}

Json SerializeOperation(const OperationStatus& value) {
    static const char* kinds[] = {"prepare_source", "create", "rebuild",   "replace_source", "enable",
                                  "disable",        "action", "placement", "gaze",           "delete"};
    static const char* phases[] = {"waiting", "running", "returned", "failed", "cancelled", "superseded"};
    return {{"id", std::to_string(value.id)},
            {"kind", kinds[static_cast<int>(value.kind)]},
            {"phase", phases[static_cast<int>(value.phase)]},
            {"character", std::to_string(value.character)},
            {"source_request", std::to_string(value.source_request)},
            {"revision", std::to_string(value.revision)},
            {"creation", std::to_string(value.creation)},
            {"action_intent", std::to_string(value.action_intent)},
            {"terminal", value.Terminal()},
            {"detail", value.detail}};
}

Json SerializeRuntime(const ApplicationSnapshot& s) {
    Json out = {{"prepared", s.prepared},   {"closing", s.closing},
                {"closed", s.closed},       {"camera_presentations", s.camera_presentations},
                {"global_follow_policy", SerializeFollowPolicy(s.global_follow_policy)},
                {"follow_formations", Json::parse(EncodeFollowFormations(s.follow_formations))},
                {"map_error", s.map_error}, {"binding_errors", s.binding_errors},
                {"scene", nullptr}};
    if (s.scene)
        out["scene"] = {{"key", s.scene->key}, {"incarnation", std::to_string(s.scene->incarnation)}};
    out["layouts"] = {
        {"available", s.layouts.available}, {"sequence", std::to_string(s.layouts.sequence)}, {"maps", Json::object()}};
    for (const auto& entry : s.layouts.maps) {
        const auto& m = entry.second;
        out["layouts"]["maps"][entry.first] = {{"initialized", m.initialized},
                                               {"busy", m.busy},
                                               {"phase", LayoutPhaseName(m.phase)},
                                               {"error", m.error},
                                               {"storage_error", m.storage_error},
                                               {"operation", LayoutActivityName(m.operation)},
                                               {"name", m.name},
                                               {"command", std::to_string(m.command)},
                                               {"revision", std::to_string(m.revision)},
                                               {"saved_revision", std::to_string(m.saved_revision)},
                                               {"snapshots", m.names}};
    }
    return out;
}

Json SerializeSources(const ApplicationSnapshot& s) {
    Json out = Json::object();
    if (!s.catalog)
        return out;
    static const char* phases[] = {"queued", "preparing", "ready", "unresolved", "failed"};
    for (const auto& entry : s.catalog->sources) {
        const auto& r = *entry.second;
        Json row = {{"phase", phases[static_cast<int>(r.phase)]},
                    {"error", r.error},
                    {"errors", r.result.errors},
                    {"finished", r.result.finished}};
        if (const auto* npc = std::get_if<BrowseNpc>(&r.input))
            row["input"] = {{"kind", "npc"}, {"npc_id", std::to_string(npc->id)}};
        else if (const auto* player = std::get_if<BrowsePlayer>(&r.input)) {
            row["input"] = {{"kind", "player"},
                            {"player_id", std::to_string(player->key.id)},
                            {"enhanced", player->key.enhanced},
                            {"skin", player->key.skin}};
        } else if (const auto* skin = std::get_if<BrowseSkin>(&r.input))
            row["input"] = {{"kind", "skin"}, {"skin_id", std::to_string(skin->skin_id)}};
        else if (const auto* monster = std::get_if<BrowseMonster>(&r.input))
            row["input"] = {{"kind", "monster"}, {"monster_id", std::to_string(monster->id)}};
        else
            row["input"] = {{"kind", "package"}, {"package_id", std::get<CharacterPackage>(r.input).id}};
        if (r.result.character)
            row["package"] = {{"id", r.result.character->id}, {"name", r.result.character->display_name}};
        out[std::to_string(entry.first)] = std::move(row);
    }
    return out;
}

Json SerializeSnapshot(const ApplicationSnapshot& s, bool include_dev_fields) {
    Json out = {{"runtime", SerializeRuntime(s)},
                {"characters", Json::object()},
                {"operations", Json::object()},
                {"sources", SerializeSources(s)},
                {"catalog_url", "/v1/catalog"},
                {"actions_url_template", "/v1/characters/{id}/actions"},
                {"tasks_url_template", "/v1/characters/{id}/tasks"}};
    for (const auto& c : s.characters)
        out["characters"][std::to_string(c.id)] = SerializeActor(c, include_dev_fields);
    for (const auto& o : s.operations.entries)
        out["operations"][std::to_string(o.first)] = SerializeOperation(o.second);
    return out;
}

Json SerializeCatalog(const ApplicationSnapshot& s) {
    Json out = {{"available", bool(s.catalog)},
                {"sources", SerializeSources(s)},
                {"npcs", Json::array()},
                {"players", Json::array()},
                {"skins", Json::array()},
                {"monsters", Json::array()}};
    if (!s.catalog)
        return out;
    const auto& c = *s.catalog;
    out["requested"] = c.requested;
    out["attempted"] = c.attempted;
    out["error"] = c.error;
    out["table_error"] = c.table_error;
    out["text_language"] = c.text_language;
    out["localization_error"] = c.localization_error;
    if (c.rows) {
        for (const auto& r : c.rows->npcs.rows)
            out["npcs"].push_back({{"npc_id", std::to_string(r.id)},
                                   {"character_config", r.character_config},
                                   {"model_config", r.model_config},
                                   {"name", r.name}});
        for (const auto& r : c.rows->players.rows)
            out["players"].push_back({{"player_id", std::to_string(r.id)},
                                      {"avatar", std::to_string(r.avatar)},
                                      {"enhanced", r.enhanced},
                                      {"skin", r.skin},
                                      {"character_config", r.character_config},
                                      {"prefab", r.prefab},
                                      {"name", r.name},
                                      {"path_name", r.path_name},
                                      {"default_skin_name", r.default_skin_name}});
        for (const auto& r : c.rows->monsters.rows)
            out["monsters"].push_back({{"monster_id", std::to_string(r.id)},
                                       {"group_id", std::to_string(r.group_id)},
                                       {"rank", static_cast<int>(r.rank)},
                                       {"atlas_sort", r.atlas_sort},
                                       {"camp_id", r.camp_id},
                                       {"camp_name", r.camp_name},
                                       {"character_config", r.character_config},
                                       {"prefab", r.prefab},
                                       {"name", r.name}});
    }
    if (c.skins) {
        out["skins_complete"] = c.skins->complete;
        out["skin_errors"] = c.skins->errors;
        for (const auto& row : c.skins->rows)
            out["skins"].push_back({{"skin_id", std::to_string(row.skin_id)},
                                    {"avatar_id", std::to_string(row.avatar_id)},
                                    {"name", row.name}});
    }
    return out;
}

Json SerializeActions(const ApplicationSnapshot& s, std::uint64_t character) {
    const SceneCharacterStatus* actor = nullptr;
    for (const auto& c : s.characters)
        if (c.id == character) {
            actor = &c;
            break;
        }
    if (!actor)
        throw std::out_of_range("character not found");
    Json out = {{"character", std::to_string(character)},
                {"available", !actor->program_actions.empty()},
                {"revision", "0"},
                {"finished", false},
                {"configured", Json::array()},
                {"ready", Json::array()},
                {"npc", Json::array()},
                {"program", Json::array()},
                {"reactions", Json::array()}};
    for (const auto& [key, state] : actor->program_actions)
        out["program"].push_back(
            {{"action", {{"kind", "program"}, {"program", actor->visual_program}, {"action", key}}}, {"state", state}});
    if (const auto* c = s.catalog ? s.catalog->Actions(character) : nullptr) {
        out["available"] = true;
        out["revision"] = std::to_string(c->revision);
        out["finished"] = c->actions.finished;
        out["domain_ready"] = {{"exploration", c->actions.Ready(ActionDomain::Exploration)},
                               {"battle", c->actions.Ready(ActionDomain::Battle)}};
        for (const auto& p : c->actions.proposals)
            out["configured"].push_back(Configured(p.domain, p.state));
        for (const auto& row : c->actions.visual_states)
            if (row.value.flag.available)
                for (bool recover : {false, true}) {
                    const auto query = QueryVisualAction(row, recover);
                    out["reactions"].push_back({{"action",
                                                 {{"kind", "visual_behavior"},
                                                  {"source", row.character_config},
                                                  {"flag", row.value.flag.value},
                                                  {"recover", recover}}},
                                                {"available", query.available},
                                                {"issues", query.issues},
                                                {"body_source", row.source},
                                                {"expression_source", row.expression_source},
                                                {"occur", row.value.occur.resolved_state.value},
                                                {"loop", row.value.loop.resolved_state.value},
                                                {"recovery", row.value.recover.resolved_state.value},
                                                {"expression", row.expression.value},
                                                {"scope", {"body", "expression", "blink"}}});
                }
        for (const auto& set : c->actions.ready_actions)
            for (std::size_t i = 0; i < set->poses.size(); ++i) {
                const auto& pose = set->poses[i];
                Json attacks = Json::array();
                for (const auto* a : ReadyAttacks(c->actions, *set, pose))
                    attacks.push_back(Configured(a->domain, a->state));
                out["ready"].push_back(
                    {{"action", {{"kind", "ready"}, {"source", set->source}, {"pose", std::to_string(i)}}},
                     {"label", pose.label},
                     {"state", pose.state},
                     {"attacks", std::move(attacks)}});
            }
    }
    const auto npc = s.npc_actions.find(character);
    if (npc != s.npc_actions.end() && npc->second->creation == actor->creations)
        for (const auto& m : npc->second->source.motions)
            out["npc"].push_back({{"action", {{"kind", "npc"}, {"id", std::to_string(m.id)}}},
                                  {"name", m.name.available ? m.name.value : m.indexed_name}});
    return out;
}

Json SerializeTasks(const ApplicationSnapshot& snapshot, std::uint64_t id) {
    Json entries = Json::array();
    for (const auto& entry : CharacterTasks(snapshot, id)) {
        static const char* kinds[] = {"npc",     "configured_clip", "ready", "reaction",
                                      "program", "sequence",        "idle",  "setting"};
        Json command = std::visit(
            [](const auto& value) -> Json {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, ControlCharacterTask>)
                    return task_codec::TaskCommand(value);
                else if constexpr (std::is_same_v<T, IdleCharacter>)
                    return {{"op", "idle"}, {"character", std::to_string(value.id)}};
                else if constexpr (std::is_same_v<T, SelectCharacterAction>) {
                    Json action;
                    if (const auto* npc = std::get_if<NpcMotion>(&value.action.request))
                        action = npc->package ? Json{{"kind", "npc_package"},
                                                     {"package", npc->package->package_id},
                                                     {"key", npc->package->action_key}}
                                              : Json{{"kind", "npc"}, {"id", std::to_string(npc->id)}};
                    else if (const auto* program = std::get_if<ProgramAction>(&value.action.request))
                        action = {{"kind", "program"},
                                  {"program", program->program},
                                  {"action", program->action},
                                  {"choices", program->choices}};
                    else
                        throw std::logic_error("unsupported task directory action backend");
                    return {{"op", "action"}, {"character", std::to_string(value.id)}, {"action", std::move(action)}};
                } else if constexpr (std::is_same_v<T, SelectCatalogAction>) {
                    auto action = std::visit(
                        [](const auto& key) -> Json {
                            using K = std::decay_t<decltype(key)>;
                            if constexpr (std::is_same_v<K, ConfiguredActionKey>)
                                return Configured(key.domain, key.state);
                            else if constexpr (std::is_same_v<K, ReadyActionKey>)
                                return {{"kind", "ready"}, {"source", key.source}, {"pose", std::to_string(key.pose)}};
                            else
                                return {{"kind", "visual_behavior"},
                                        {"source", key.character_config},
                                        {"flag", key.flag},
                                        {"recover", key.recover},
                                        {"occurrence", DeathOccurrenceName(key.occurrence)}};
                        },
                        value.action.key);
                    return {{"op", "action"},
                            {"character", std::to_string(value.id)},
                            {"revision", std::to_string(value.action.revision)},
                            {"action", std::move(action)}};
                } else
                    throw std::logic_error("unsupported task directory command");
            },
            entry.command);
        const char* available = entry.query.availability == TaskAvailability::Available     ? "available"
                                : entry.query.availability == TaskAvailability::Unavailable ? "unavailable"
                                                                                            : "unknown";
        Json reasons = Json::array(), sources = Json::array(), inputs = Json::object();
        for (const auto& reason : entry.query.reasons)
            reasons.push_back({{"source", reason.source}, {"detail", reason.detail}});
        for (const auto& source : entry.sources)
            sources.push_back({{"document", source.document}, {"field", source.field}});
        for (const auto& input : entry.inputs) {
            static const char* types[] = {"bool", "integer", "number", "text"};
            Json description = {{"type", types[static_cast<int>(input.type)]}};
            if (input.default_value)
                std::visit([&](const auto& value) { description["default"] = value; }, *input.default_value);
            if (!input.label.empty())
                description["label"] = input.label;
            if (!input.description.empty())
                description["description"] = input.description;
            description["diagnostic"] = input.diagnostic;
            if (!input.choices.empty()) {
                description["choices"] = Json::array();
                for (const auto& choice : input.choices) {
                    Json option = {{"label", choice.label}, {"diagnostic", choice.diagnostic}};
                    std::visit([&](const auto& value) { option["value"] = value; }, choice.value);
                    description["choices"].push_back(std::move(option));
                }
            }
            inputs[input.name] = std::move(description);
        }
        entries.push_back({{"backend", kinds[static_cast<int>(entry.kind)]},
                           {"domain", FormatDomain(entry.domain)},
                           {"mode", entry.mode == TaskExecutionMode::Input ? "input" : "replace"},
                           {"trigger", entry.trigger == TaskTrigger::Event      ? "event"
                                       : entry.trigger == TaskTrigger::Internal ? "internal"
                                                                                : "user"},
                           {"label", entry.label},
                           {"detail", entry.detail},
                           {"recovery", entry.recovery},
                           {"availability", available},
                           {"reasons", std::move(reasons)},
                           {"sources", std::move(sources)},
                           {"inputs", std::move(inputs)},
                           {"configurable", CanConfigureTask(entry)},
                           {"diagnostic", entry.diagnostic},
                           {"setting_contexts", entry.setting_contexts},
                           {"bindings",
                            {{"targets", entry.bindings.targets},
                             {"anchors", entry.bindings.anchors},
                             {"choices", entry.bindings.choices},
                             {"collections", entry.bindings.collections}}},
                           {"command", std::move(command)}});
        if (entry.query.facets) {
            auto name = [](auto value) {
                return value == TaskAvailability::Available     ? "available"
                       : value == TaskAvailability::Unavailable ? "unavailable"
                                                                : "unknown";
            };
            entries.back()["facets"] = {{"path", name(entry.query.facets->path)},
                                        {"inputs", name(entry.query.facets->inputs)},
                                        {"binding", name(entry.query.facets->binding)}};
        }
    }
    return {{"character", std::to_string(id)}, {"entries", std::move(entries)}};
}

Json SerializeReply(const CommandReply& r) {
    Json out = {{"serial", std::to_string(r.serial)},
                {"accepted", r.accepted},
                {"error", r.error},
                {"character", std::to_string(r.character)},
                {"source_request", std::to_string(r.source_request)},
                {"action_intent", std::to_string(r.action_intent)},
                {"operation", std::to_string(r.operation)}};
    if (r.task_catalog_revision)
        out["task_catalog_revision"] = std::to_string(r.task_catalog_revision);
    if (r.npc_action_packages_revision)
        out["npc_action_packages_revision"] = std::to_string(r.npc_action_packages_revision);
    if (r.task)
        out["task"] = task_codec::TaskResult(*r.task);
    return out;
}

std::optional<CharacterCommand> TryParseStandardCommand(const Json& v) {
    const auto op = ParseNonEmptyText(v.at("op"));
    if (op == "task_query" || op == "task_select" || op == "task_finish" || op == "task_cancel") {
        (void)ParseId(v.at("character"));
        (void)ParseId(v.at("creation"));
        if (v.contains("targets"))
            for (const auto& target : v.at("targets").items())
                if (!target.value().is_null())
                    (void)ParseId(target.value());
        return task_codec::ParseTaskCommand(v);
    }
    if (op == "layout") {
        RequireFields(v, {"op", "operation", "name", "overwrite", "scene"});
        const auto action = ParseNonEmptyText(v.at("operation"));
        LayoutOperation operation;
        if (action == "refresh")
            operation = LayoutOperation::Refresh;
        else if (action == "save")
            operation = LayoutOperation::Save;
        else if (action == "load")
            operation = LayoutOperation::Load;
        else if (action == "delete")
            operation = LayoutOperation::Delete;
        else if (action == "retry_current")
            operation = LayoutOperation::RetryCurrent;
        else if (action == "keep_current")
            operation = LayoutOperation::KeepCurrent;
        else
            throw std::invalid_argument("unknown layout operation");
        return LayoutCommand{operation, v.value("name", std::string{}), v.value("overwrite", false),
                             v.value("scene", std::string{})};
    }
    if (op == "catalog") {
        RequireFields(v, {"op", "refresh"});
        return RequestCatalog{v.value("refresh", false)};
    }
    if (op == "prepare_source") {
        RequireFields(v, {"op", "source"});
        const auto& s = v.at("source");
        const auto kind = ParseNonEmptyText(s.at("kind"));
        if (kind == "npc") {
            RequireFields(s, {"kind", "npc_id"});
            return PrepareSource{BrowseNpc{ParseU32(s.at("npc_id"))}};
        }
        if (kind == "player") {
            RequireFields(s, {"kind", "player_id", "enhanced", "skin"});
            BrowsePlayer source;
            source.key = {ParseU32(s.at("player_id")), s.contains("enhanced") ? ParseU32(s.at("enhanced")) : 0,
                          s.contains("skin") ? ParseU32(s.at("skin")) : 0};
            return PrepareSource{source};
        }
        if (kind == "skin") {
            RequireFields(s, {"kind", "skin_id"});
            return PrepareSource{BrowseSkin{ParseU32(s.at("skin_id"))}};
        }
        if (kind == "monster") {
            RequireFields(s, {"kind", "monster_id"});
            return PrepareSource{BrowseMonster{ParseU32(s.at("monster_id"))}};
        }
        throw std::invalid_argument(
            "source kind must be npc, player, skin or monster; external asset upload is not exposed");
    }
    if (op == "retry_source" || op == "release_source") {
        RequireFields(v, {"op", "source_request"});
        const auto id = ParseId(v.at("source_request"));
        if (op == "retry_source")
            return RetrySource{id};
        return ReleaseSource{id};
    }
    if (op == "expression_profile") {
        RequireFields(v, {"op", "character", "pose", "transition"});
        ExpressionSelection selection;
        if (!v.at("pose").is_null())
            selection.pose = ParseNonEmptyText(v.at("pose"));
        if (v.contains("transition"))
            selection.transition_seconds = ParseFiniteFloat(v.at("transition"));
        if (selection.transition_seconds < 0)
            throw std::invalid_argument("expression transition must be nonnegative");
        return SelectCharacterExpression{ParseId(v.at("character")), std::move(selection)};
    }
    if (op == "create") {
        RequireFields(v, {"op", "source_request", "scene", "placement", "near_player", "player_world_offset",
                          "task_catalog", "transient"});
        AddPreparedCharacter out;
        out.source_request = ParseId(v.at("source_request"));
        out.scene = v.value("scene", std::string());
        out.task_catalog = v.value("task_catalog", std::string());
        out.transient = v.value("transient", false);
        if (v.contains("task_catalog") &&
            (out.task_catalog.empty() || out.task_catalog.find('\0') != std::string::npos))
            throw std::invalid_argument("task_catalog must be a nonempty catalog ID");
        if (v.contains("placement"))
            out.placement = ParsePlacement(v.at("placement"));
        out.near_player = v.value("near_player", false);
        if (v.contains("player_world_offset"))
            out.player_world_offset = ParsePosition(v.at("player_world_offset"));
        return out;
    }
    if (op == "replace_source") {
        RequireFields(v, {"op", "character", "source_request"});
        return ReplacePreparedCharacter{ParseId(v.at("character")), ParseId(v.at("source_request")), {}, {}};
    }
    if (op == "enable") {
        RequireFields(v, {"op", "character", "enabled"});
        return EnableCharacter{ParseId(v.at("character")), v.at("enabled").get<bool>()};
    }
    if (op == "playback_rate") {
        RequireFields(v, {"op", "character", "rate"});
        const auto rate = ParseU32(v.at("rate"));
        if (rate != 1 && rate != 2)
            throw std::invalid_argument("playback rate must be 1 or 2");
        return SetCharacterPlaybackRate{ParseId(v.at("character")), rate};
    }
    if (op == "rebuild") {
        RequireFields(v, {"op", "character"});
        return RebuildCharacter{ParseId(v.at("character"))};
    }
    if (op == "delete") {
        RequireFields(v, {"op", "character"});
        return DeleteCharacter{ParseId(v.at("character"))};
    }
    if (op == "idle") {
        RequireFields(v, {"op", "character"});
        return IdleCharacter{ParseId(v.at("character"))};
    }
    if (op == "browse_actions") {
        RequireFields(v, {"op", "character"});
        return BrowseCharacterActions{ParseId(v.at("character"))};
    }
    if (op == "browse_npc_actions") {
        RequireFields(v, {"op", "character"});
        return ReadCharacterNpcActions{ParseId(v.at("character"))};
    }
    if (op == "place") {
        RequireFields(v, {"op", "character", "placement", "relative"});
        return PlaceCharacter{ParseId(v.at("character")), ParsePlacement(v.at("placement")), v.value("relative", false)};
    }
    if (op == "look") {
        RequireFields(v, {"op", "character", "mode", "target", "point", "max_distance"});
        LookIntent look;
        const auto mode = ParseNonEmptyText(v.at("mode"));
        if (v.contains("max_distance")) {
            look.max_distance = ParseFiniteFloat(v.at("max_distance"));
            if (look.max_distance < 0)
                throw std::invalid_argument("gaze distance must be nonnegative");
        }
        if (mode == "automatic")
            look.mode = LookMode::Automatic;
        else if (mode == "disabled")
            look.mode = LookMode::Disabled;
        else if (mode == "player")
            look.mode = LookMode::Player;
        else if (mode == "instance") {
            look.mode = LookMode::Instance;
            look.target = ParseId(v.at("target"));
        } else if (mode == "point") {
            look.mode = LookMode::Point;
            look.point = ParsePosition(v.at("point"));
        } else
            throw std::invalid_argument("unknown gaze mode");
        return LookCharacter{ParseId(v.at("character")), look};
    }
    if (op == "follow") {
        // Accept formation_slot in older requests. Slot ownership is always automatic.
        RequireFields(v, {"op", "character", "mode", "target", "distances", "use_global_policy", "policy",
                          "formation_slot", "slot_offset"});
        FollowIntent follow;
        const auto mode = ParseNonEmptyText(v.at("mode"));
        if (mode == "disabled")
            follow.mode = FollowMode::Disabled;
        else if (mode == "player")
            follow.mode = FollowMode::Player;
        else if (mode == "instance") {
            follow.mode = FollowMode::Instance;
            follow.target = ParseId(v.at("target"));
        } else
            throw std::invalid_argument("unknown follow mode");
        if (v.contains("use_global_policy"))
            follow.use_global_policy = v.at("use_global_policy").get<bool>();
        if (v.contains("distances")) {
            const auto& d = v.at("distances");
            RequireFields(d, {"stop", "walk", "run", "sprint", "teleport"});
            if (d.contains("stop"))
                follow.distances.stop_distance = ParseFiniteFloat(d.at("stop"));
            if (d.contains("walk"))
                follow.distances.walk_distance = ParseFiniteFloat(d.at("walk"));
            if (d.contains("run"))
                follow.distances.run_distance = ParseFiniteFloat(d.at("run"));
            if (d.contains("sprint"))
                follow.distances.sprint_distance = ParseFiniteFloat(d.at("sprint"));
            if (d.contains("teleport"))
                follow.distances.teleport_distance = ParseFiniteFloat(d.at("teleport"));
        }
        if (v.contains("policy"))
            follow.policy_override = ParseFollowPolicy(v.at("policy"), follow.policy_override);
        if (v.contains("slot_offset")) {
            const auto& o = v.at("slot_offset");
            RequireFields(o, {"x", "z"});
            if (o.contains("x"))
                follow.slot_offset_x = ParseFiniteFloat(o.at("x"));
            if (o.contains("z"))
                follow.slot_offset_z = ParseFiniteFloat(o.at("z"));
        }
        return FollowCharacter{ParseId(v.at("character")), follow};
    }
    if (op == "follow_policy") {
        RequireFields(v, {"op", "policy"});
        return SetGlobalFollowPolicy{ParseFollowPolicy(v.at("policy"))};
    }
    if (op == "follow_formations") {
        RequireFields(v, {"op", "library"});
        return SetFollowFormations{DecodeFollowFormations(v.at("library").dump())};
    }
    if (op == "default_state") {
        RequireFields(v, {"op", "character"});
        return ReturnToDefaultState{ParseId(v.at("character"))};
    }
    if (op == "action") {
        RequireFields(v, {"op", "character", "revision", "action"});
        const auto id = ParseId(v.at("character"));
        const auto& a = v.at("action");
        const auto kind = ParseNonEmptyText(a.at("kind"));
        if (kind == "npc_package") {
            RequireFields(a, {"kind", "package", "key"});
            NpcMotion motion;
            motion.package = NpcPackageSelection{ParseNonEmptyText(a.at("package")), ParseNonEmptyText(a.at("key"))};
            return SelectCharacterAction{id, {ActionDomain::Exploration, std::move(motion)}};
        }
        if (kind == "npc") {
            RequireFields(a, {"kind", "id"});
            return SelectCharacterAction{id, {ActionDomain::Exploration, NpcMotion{ParseU32(a.at("id"))}}};
        }
        if (kind == "program") {
            RequireFields(a, {"kind", "program", "action", "choices"});
            ProgramAction selection{ParseNonEmptyText(a.at("program")), ParseNonEmptyText(a.at("action")),
                                    a.value("choices", std::map<std::string, std::string>{})};
            for (const auto& [key, value] : selection.choices) {
                ParseNonEmptyText(key);
                ParseNonEmptyText(value);
            }
            return SelectCharacterAction{id, {ActionDomain::Battle, std::move(selection)}};
        }
        const auto revision = ParseId(v.at("revision"));
        if (kind == "configured") {
            RequireFields(a, {"kind", "domain", "state"});
            return SelectCatalogAction{
                id, {revision, ConfiguredActionKey{ParseDomain(a.at("domain")), ParseNonEmptyText(a.at("state"))}}};
        }
        if (kind == "ready") {
            RequireFields(a, {"kind", "source", "pose"});
            return SelectCatalogAction{
                id,
                {revision, ReadyActionKey{ParseNonEmptyText(a.at("source")),
                                          static_cast<std::size_t>(ParseId(a.at("pose")))}}};
        }
        if (kind == "visual_behavior") {
            RequireFields(a, {"kind", "source", "flag", "recover", "occurrence"});
            const auto& flag = a.at("flag");
            if (!flag.is_number_integer() || (flag.is_number_unsigned() ? flag.get<std::uint64_t>() > INT32_MAX
                                                                        : flag.get<std::int64_t>() < INT32_MIN ||
                                                                              flag.get<std::int64_t>() > INT32_MAX))
                throw std::invalid_argument("visual behavior flag must be int32");
            return SelectCatalogAction{
                id,
                {revision, VisualActionKey{ParseNonEmptyText(a.at("source")), flag.get<std::int32_t>(),
                                           a.at("recover").get<bool>(),
                                           ParseDeathOccurrence(a.value("occurrence", std::string("default")))}}};
        }
        throw std::invalid_argument("unknown action kind");
    }
    return std::nullopt;
}
} // namespace hksr::framework::protocol_codec
