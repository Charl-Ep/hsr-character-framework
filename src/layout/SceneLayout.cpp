#include <hksr/framework/character/SceneCharacters.hpp>
#include <hksr/framework/layout/SceneLayout.hpp>
#include <cmath>
#include <algorithm>
#include <set>
#include <stdexcept>
#include <filesystem>
#include <tuple>

namespace hksr::framework {
namespace {
void Need(bool value, const char* message) {
    if (!value)
        throw std::invalid_argument(message);
}
bool Finite(api::Position3 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
}
SceneLayout CaptureSceneLayout(const SceneCharacters& registry, const std::string& scene) {
    SceneLayout result;
    result.scene = scene;
    result.follow_formation_id = registry.FollowFormations().active_formation_id;
    for (auto id : registry.Ids()) {
        const auto status = registry.Status(id);
        if (status.scene != scene || status.deleting)
            continue;
        const auto& plan = registry.Plan(id);
        if (plan.persistence == CharacterPersistence::Session)
            continue;
        SavedCharacter row;
        row.key = id;
        if (plan.source_intent)
            std::visit([&](const auto &source) {
                using T = std::decay_t<decltype(source)>;
                if constexpr (std::is_same_v<T, CharacterPackage>) {
                    if (!plan.package_locator)
                        throw std::runtime_error("external layout source has no recoverable package locator");
                    Need(plan.package_locator->expected_package_id == source.id, "package locator identity differs from source intent");
                    row.source = *plan.package_locator;
                } else
                    row.source = source;
            }, *plan.source_intent);
        else if (plan.package_locator && plan.package.source == SourceKind::External) {
            Need(plan.package_locator->expected_package_id == plan.package.id, "package locator identity differs from source");
            row.source = *plan.package_locator;
        } else if (plan.package.construction == ConstructionKind::BattleActor && plan.package.monster_id != 0)
            row.source = BrowseMonster{plan.package.monster_id};
        else if (plan.package.source == SourceKind::Official && !plan.package.appearance && !plan.payload)
            row.source = BrowseNpc{plan.package.npc_id};
        else
            throw std::runtime_error("layout source identity unavailable for character " + std::to_string(id));
        row.placement = status.placement;
        row.look = status.capabilities.supports_gaze ? status.look : LookIntent{};
        row.follow = status.capabilities.supports_follow ? status.follow.intent : FollowIntent{};
        row.enabled = status.enabled;
        row.restore = registry.CaptureRestoreState(id);
        row.task_catalog = status.task_catalog;
        if (const auto& action = registry.DesiredAction(id)) {
            if (const auto* npc = std::get_if<NpcMotion>(&action->request))
                row.action = *npc;
            else if (const auto* program = std::get_if<ProgramAction>(&action->request))
                row.action = *program;
            else if (std::holds_alternative<BattleIdle>(action->request))
                row.action = BattleIdle{};
            else if (const auto* visual = std::get_if<VisualState>(&action->request)) {
                Need(visual->value.flag.available, "visual behavior identity unavailable");
                row.action = VisualActionKey{visual->character_config, visual->value.flag.value, visual->recover,
                                             visual->occurrence};
            } else if (const auto* configured = std::get_if<FreeStyleState>(&action->request))
                row.action = SavedConfiguredAction{action->domain, configured->name, configured->controller_observed};
            else if (const auto* animator = std::get_if<AnimatorState>(&action->request)) {
                Need(animator->layer == 0, "independent controller layers are not persistent configured actions");
                row.action = SavedConfiguredAction{action->domain, animator->name};
            } else if (const auto* ready = std::get_if<ReadyState>(&action->request)) {
                Need(ready->actions && ready->pose < ready->actions->poses.size(), "ready source unavailable");
                const auto& pose = ready->actions->poses[ready->pose];
                row.action = SavedReadyAction{ready->actions->source, pose.state, pose.skill_name, pose.variant_index};
            } else
                throw std::runtime_error("development-only action cannot be saved for character " + std::to_string(id));
        }
        result.characters.push_back(std::move(row));
    }
    // A deleted target is an unbound alias, not a dangling process-local ID.
    // Preserve that distinction so a later default cannot retarget the action.
    std::set<std::uint64_t> retained;
    for (const auto& row : result.characters)
        retained.insert(row.key);
    for (auto& row : result.characters) {
        auto prune = [&](auto& targets) {
            for (auto& [name, id] : targets)
                if (id && !retained.count(id))
                    id = 0;
        };
        if (row.restore.task_selection)
            prune(row.restore.task_selection->visual.targets);
        if (row.restore.visual_state) {
            if (row.restore.visual_state->scene)
                prune(row.restore.visual_state->scene->inputs.targets);
            auto& instances = row.restore.visual_state->contexts;
            instances.erase(std::remove_if(instances.begin(), instances.end(),
                                           [&](const auto& context) {
                                               return context.binding && (!retained.count(context.binding->receiver) ||
                                                                          !retained.count(context.binding->caster));
                                           }),
                            instances.end());
            for (auto& context : row.restore.visual_state->contexts)
                prune(context.inputs.targets);
        }
    }
    ValidateSceneLayout(result);
    return result;
}
std::optional<PlacedAction> RestoreLayoutAction(const std::optional<SavedAction>& action,
                                                const ActionCatalogStatus& catalog,
                                                const api::VisualReactionInput* death_names) {
    if (!action)
        return {};
    return std::visit(
        [&](const auto& value) -> PlacedAction {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, NpcMotion>)
                return {ActionDomain::Exploration, value};
            else if constexpr (std::is_same_v<T, ProgramAction>)
                return {ActionDomain::Battle, value};
            else if constexpr (std::is_same_v<T, BattleIdle>)
                return {ActionDomain::Battle, value};
            else if constexpr (std::is_same_v<T, VisualActionKey>)
                return {ActionDomain::Battle, ResolveVisualAction(catalog, value, death_names)};
            else if constexpr (std::is_same_v<T, SavedConfiguredAction>) {
                // This identity came from an observed official successor, not the
                // selectable config catalogue. Recheck membership at playback on
                // the newly loaded Animator; never persist numeric runtime hashes.
                if (value.controller_observed)
                    return {value.domain, FreeStyleState{value.state, 0, 0, {}, true}};
                if (!catalog.Ready(value.domain))
                    throw std::runtime_error("action data is still being read");
                for (const auto& candidate : catalog.proposals)
                    if (candidate.domain == value.domain && candidate.state == value.state)
                        return {candidate.domain, candidate.Request()};
                throw std::runtime_error("saved configured action is absent: " + value.state);
            } else {
                if (!catalog.Ready(ActionDomain::Battle))
                    throw std::runtime_error("action data is still being read");
                std::optional<ReadyState> found;
                for (const auto& set : catalog.ready_actions)
                    if (set->source == value.source)
                        for (std::size_t i = 0; i < set->poses.size(); ++i) {
                            const auto& pose = set->poses[i];
                            if (pose.state != value.state || pose.skill_name != value.skill ||
                                pose.variant_index != value.variant)
                                continue;
                            if (found)
                                throw std::runtime_error("saved ready action is ambiguous: " + value.state);
                            found = ReadyState{set, i};
                        }
                if (!found)
                    throw std::runtime_error("saved ready action is absent: " + value.state);
                return {ActionDomain::Battle, *found};
            }
        },
        *action);
}
void ValidateSceneLayout(const SceneLayout& layout) {
    Need(!layout.scene.empty() && layout.scene.find('\0') == std::string::npos, "layout needs a map identity");
    Need(layout.follow_formation_id.find('\0') == std::string::npos, "invalid saved follow formation id");
    std::set<std::uint64_t> keys;
    for (const auto& row : layout.characters) {
        Need(row.key && keys.insert(row.key).second, "duplicate or zero layout character key");
        if (const auto *locator = std::get_if<PackageLocator>(&row.source)) {
            Need(!locator->descriptor_file.empty() && locator->descriptor_file.find('\0') == std::string::npos &&
                     std::filesystem::u8path(locator->descriptor_file).is_absolute(), "invalid package descriptor locator");
            Need(!locator->expected_package_id.empty() && locator->expected_package_id.find('\0') == std::string::npos,
                 "invalid package locator identity");
        }
        if (const auto &expression = row.restore.expression_selection) {
            Need(std::isfinite(expression->transition_seconds) && expression->transition_seconds >= 0,
                 "invalid expression transition");
            Need(!expression->pose || (!expression->pose->empty() && expression->pose->find('\0') == std::string::npos),
                 "invalid expression pose key");
        }
        for (const auto& [setting_id, setting_value] : row.restore.package_settings) {
            Need(!setting_id.empty() && setting_id.find('\0') == std::string::npos, "invalid saved package setting id");
            std::visit(
                [](const auto& v) {
                    using T = std::decay_t<decltype(v)>;
                    if constexpr (std::is_same_v<T, float>)
                        Need(std::isfinite(v), "invalid saved package setting number");
                    else if constexpr (std::is_same_v<T, std::string>)
                        Need(!v.empty() && v.find('\0') == std::string::npos, "invalid saved package setting choice");
                },
                setting_value);
        }
        Need(row.restore.presentation_phase.find('\0') == std::string::npos, "invalid saved presentation phase");
        Need(row.restore.playback_rate == 1 || row.restore.playback_rate == 2, "playback rate must be 1 or 2");
        if (row.restore.visual_state)
            ValidateVisualSnapshot(*row.restore.visual_state);
        if (row.restore.manual_reaction)
            Need(!row.restore.manual_reaction->source.empty() && row.restore.manual_reaction->source.find('\0') == std::string::npos,
                 "invalid saved visual reaction source");
        Need(row.task_catalog.find('\0') == std::string::npos, "invalid saved task catalog");
        if (row.restore.task_selection) {
            Need(!row.action && row.restore.task_selection->task.catalog == row.task_catalog,
                 "saved task binding conflicts with action or catalog");
            ValidateTaskSelection(*row.restore.task_selection);
        }
        if (const auto* npc = std::get_if<BrowseNpc>(&row.source))
            Need(npc->id != 0, "NPC source ID must be nonzero");
        if (const auto* player = std::get_if<BrowsePlayer>(&row.source))
            Need(player->key.id != 0, "player source ID must be nonzero");
        if (const auto* skin = std::get_if<BrowseSkin>(&row.source))
            Need(skin->skin_id != 0, "skin source ID must be nonzero");
        if (const auto* monster = std::get_if<BrowseMonster>(&row.source))
            Need(monster->id != 0, "monster source ID must be nonzero");
        Need(Finite(row.placement.position) && Finite(row.look.point), "nonfinite layout coordinate");
        Need(std::isfinite(row.look.max_distance) && row.look.max_distance >= 0, "invalid saved gaze distance");
        const auto q = row.placement.rotation;
        const double norm = double(q.x) * q.x + double(q.y) * q.y + double(q.z) * q.z + double(q.w) * q.w;
        Need(std::isfinite(norm) && std::abs(norm - 1) < 0.001, "layout rotation must be a unit quaternion");
        Need(row.look.mode == LookMode::Automatic || row.look.mode == LookMode::Disabled ||
                 row.look.mode == LookMode::Player || row.look.mode == LookMode::Instance ||
                 row.look.mode == LookMode::Point,
             "invalid gaze mode");
        Need(row.follow.mode == FollowMode::Disabled || row.follow.mode == FollowMode::Player ||
                 row.follow.mode == FollowMode::Instance,
             "invalid follow mode");
        {
            const auto& d = row.follow.distances;
            auto finite_nonneg = [](float v) { return std::isfinite(v) && v >= 0.f; };
            Need(finite_nonneg(d.stop_distance) && finite_nonneg(d.walk_distance) && finite_nonneg(d.run_distance) &&
                     finite_nonneg(d.sprint_distance) && finite_nonneg(d.teleport_distance) && d.stop_distance >= 0.2f &&
                     d.walk_distance >= d.stop_distance && d.run_distance >= d.walk_distance &&
                     d.sprint_distance >= d.run_distance && d.teleport_distance >= d.sprint_distance,
                 "invalid saved follow distances");
            Need(std::isfinite(row.follow.slot_offset_x) && std::isfinite(row.follow.slot_offset_z) &&
                     std::abs(row.follow.slot_offset_x) <= 12.f && std::abs(row.follow.slot_offset_z) <= 12.f,
                 "invalid saved follow slot offset");
        }
        if (row.action)
            std::visit(
                [](const auto& action) {
                    using T = std::decay_t<decltype(action)>;
                    if constexpr (std::is_same_v<T, NpcMotion>)
                        if (action.package)
                            Need(!action.package->package_id.empty() && !action.package->action_key.empty() &&
                                 action.package->package_id.find('\0') == std::string::npos &&
                                 action.package->action_key.find('\0') == std::string::npos,
                                 "NPC package selection needs package/key");
                        else
                            Need(action.id != 0, "NPC motion ID must be nonzero");
                    else if constexpr (std::is_same_v<T, BattleIdle>) {
                    } else if constexpr (std::is_same_v<T, VisualActionKey>)
                        Need(!action.character_config.empty() &&
                                 action.character_config.find('\0') == std::string::npos,
                             "invalid visual behavior source");
                    else if constexpr (std::is_same_v<T, ProgramAction>) {
                        auto name = [](const auto& value) {
                            return !value.empty() && value.find('\0') == std::string::npos;
                        };
                        Need(name(action.program) && name(action.action), "invalid saved program action identity");
                        for (const auto& [key, value] : action.choices)
                            Need(name(key) && name(value), "invalid saved program choice");
                    } else {
                        Need(!action.state.empty() && action.state.find('\0') == std::string::npos,
                             "saved action state is empty or invalid");
                        if constexpr (std::is_same_v<T, SavedReadyAction>)
                            Need(!action.source.empty() && action.source.find('\0') == std::string::npos &&
                                     action.variant >= -1,
                                 "invalid ready action identity");
                    }
                },
                *row.action);
    }
    for (const auto& row : layout.characters)
        if (row.look.mode == LookMode::Instance)
            Need(row.look.target != row.key && keys.count(row.look.target) != 0,
                 "gaze target must be another character in this map layout");
    for (const auto& row : layout.characters)
        if (row.follow.mode == FollowMode::Instance)
            Need(row.follow.target != row.key && keys.count(row.follow.target) != 0,
                 "follow target must be another character in this map layout");
    for (const auto& row : layout.characters)
        if (row.restore.visual_state) {
            auto check = [&](const auto& context) {
                for (const auto& [name, id] : context.inputs.targets)
                    Need(!id || keys.count(id) != 0, "visual target must be a character in this map layout");
                if (context.binding)
                    Need(keys.count(context.binding->receiver) && keys.count(context.binding->caster),
                         "context instance participants must be characters in this map layout");
            };
            if (row.restore.visual_state->scene)
                check(*row.restore.visual_state->scene);
            for (const auto& context : row.restore.visual_state->contexts)
                check(context);
        }
    for (const auto& row : layout.characters)
        if (row.restore.task_selection)
            for (const auto& [name, id] : row.restore.task_selection->visual.targets)
                Need(!id || keys.count(id) != 0, "task target must be a character in this map layout");
}
bool SameLayout(const SceneLayout& a, const SceneLayout& b) {
    if (a.scene != b.scene || a.follow_formation_id != b.follow_formation_id ||
        a.characters.size() != b.characters.size())
        return false;
    auto position = [](auto x, auto y) { return x.x == y.x && x.y == y.y && x.z == y.z; };
    for (std::size_t i = 0; i < a.characters.size(); ++i) {
        const auto& x = a.characters[i];
        const auto& y = b.characters[i];
        if (x.restore.package_settings != y.restore.package_settings ||
            bool(x.restore.expression_selection) != bool(y.restore.expression_selection))
            return false;
        if (x.restore.expression_selection &&
            (x.restore.expression_selection->pose != y.restore.expression_selection->pose ||
             x.restore.expression_selection->transition_seconds != y.restore.expression_selection->transition_seconds))
            return false;
        if (x.restore.playback_rate != y.restore.playback_rate)
            return false;
        if (x.task_catalog != y.task_catalog || bool(x.restore.task_selection) != bool(y.restore.task_selection) ||
            (x.restore.task_selection && !SameTaskSelection(*x.restore.task_selection, *y.restore.task_selection)))
            return false;
        if (bool(x.restore.visual_state) != bool(y.restore.visual_state) ||
            (x.restore.visual_state && !SameVisualSnapshot(*x.restore.visual_state, *y.restore.visual_state)))
            return false;
        if (bool(x.restore.manual_reaction) != bool(y.restore.manual_reaction) ||
            (x.restore.manual_reaction &&
             std::tie(x.restore.manual_reaction->source, x.restore.manual_reaction->flag, x.restore.manual_reaction->occurrence) !=
                 std::tie(y.restore.manual_reaction->source, y.restore.manual_reaction->flag, y.restore.manual_reaction->occurrence)))
            return false;
        if (x.key != y.key || x.enabled != y.enabled || x.placement.snap_to_ground != y.placement.snap_to_ground ||
            x.look.max_distance != y.look.max_distance || x.restore.presentation_phase != y.restore.presentation_phase ||
            x.source.index() != y.source.index() || x.look.mode != y.look.mode || x.look.target != y.look.target ||
            x.follow != y.follow || !position(x.look.point, y.look.point) ||
            !position(x.placement.position, y.placement.position))
            return false;
        const auto p = x.placement.rotation, q = y.placement.rotation;
        if (p.x != q.x || p.y != q.y || p.z != q.z || p.w != q.w)
            return false;
        if (const auto* n = std::get_if<BrowseNpc>(&x.source)) {
            if (n->id != std::get<BrowseNpc>(y.source).id)
                return false;
        } else if (const auto* s = std::get_if<BrowsePlayer>(&x.source)) {
            const auto& t = std::get<BrowsePlayer>(y.source);
            if (std::tie(s->key.id, s->key.enhanced, s->key.skin) !=
                std::tie(t.key.id, t.key.enhanced, t.key.skin))
                return false;
        } else if (const auto* skin = std::get_if<BrowseSkin>(&x.source)) {
            if (skin->skin_id != std::get<BrowseSkin>(y.source).skin_id)
                return false;
        } else if (const auto* monster = std::get_if<BrowseMonster>(&x.source)) {
            if (monster->id != std::get<BrowseMonster>(y.source).id)
                return false;
        } else if (const auto *locator = std::get_if<PackageLocator>(&x.source)) {
            const auto &other = std::get<PackageLocator>(y.source);
            if (locator->descriptor_file != other.descriptor_file ||
                locator->expected_package_id != other.expected_package_id)
                return false;
        }
        if (x.action.has_value() != y.action.has_value())
            return false;
        if (x.action) {
            if (x.action->index() != y.action->index())
                return false;
            const bool same = std::visit(
                [&](const auto& left) {
                    using T = std::decay_t<decltype(left)>;
                    const auto& right = std::get<T>(*y.action);
                    if constexpr (std::is_same_v<T, NpcMotion>)
                        return left.package && right.package
                            ? left.package->package_id == right.package->package_id &&
                              left.package->action_key == right.package->action_key
                            : !left.package && !right.package && left.id == right.id;
                    else if constexpr (std::is_same_v<T, BattleIdle>)
                        return true;
                    else if constexpr (std::is_same_v<T, VisualActionKey>)
                        return std::tie(left.character_config, left.flag, left.recover, left.occurrence) ==
                               std::tie(right.character_config, right.flag, right.recover, right.occurrence);
                    else if constexpr (std::is_same_v<T, SavedConfiguredAction>)
                        return left.domain == right.domain && left.state == right.state &&
                               left.controller_observed == right.controller_observed;
                    else if constexpr (std::is_same_v<T, ProgramAction>)
                        return std::tie(left.program, left.action, left.choices) ==
                               std::tie(right.program, right.action, right.choices);
                    else
                        return std::tie(left.source, left.state, left.skill, left.variant) ==
                               std::tie(right.source, right.state, right.skill, right.variant);
                },
                *x.action);
            if (!same)
                return false;
        }
    }
    return true;
}
}
