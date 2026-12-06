#pragma once
#include <hksr/framework/presentation/playback/ActionTypes.hpp>
#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace hksr::framework {
inline std::string NormalizeActionToken(std::string_view raw) {
    if (const auto slash = raw.find_last_of("/\\"); slash != std::string_view::npos)
        raw = raw.substr(slash + 1);
    if (const auto dot = raw.rfind('.'); dot != std::string_view::npos) {
        const auto ext = raw.substr(dot);
        if (ext.size() == 4 && (ext[1] == 'f' || ext[1] == 'F') && (ext[2] == 'b' || ext[2] == 'B') &&
            (ext[3] == 'x' || ext[3] == 'X'))
            raw = raw.substr(0, dot);
    }
    if (const auto dot = raw.rfind('.'); dot != std::string_view::npos)
        raw = raw.substr(dot + 1);
    std::string out;
    out.reserve(raw.size());
    for (unsigned char ch : raw)
        out.push_back(static_cast<char>(std::tolower(ch)));
    return out;
}

inline bool IsStandByName(std::string_view raw) {
    const auto token = NormalizeActionToken(raw);
    if (token == "standby")
        return true;
    constexpr std::string_view suffix = "_standby";
    return token.size() >= suffix.size() && token.compare(token.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Exploration locomotion primitives owned by the Movement Controller rather than
// the user-facing Action / Emote list.
inline bool IsLocomotionPrimitiveName(std::string_view raw) {
    const auto token = NormalizeActionToken(raw);
    if (token.empty())
        return false;
    if (IsStandByName(token))
        return true;
    auto starts_with = [&](std::string_view prefix) {
        return token.size() >= prefix.size() && token.compare(0, prefix.size(), prefix) == 0;
    };
    if (token == "walk" || starts_with("walk_") || starts_with("walkstop"))
        return true;
    if (token == "run" || starts_with("run_") || starts_with("runstop"))
        return true;
    if (token == "fastrun" || starts_with("fastrun_") || starts_with("fastrunstop"))
        return true;
    if (token == "sprint" || starts_with("sprint_") || starts_with("sprintstop"))
        return true;
    if (starts_with("turn_45") || starts_with("turn_90") || starts_with("turn_180") || starts_with("turninplace"))
        return true;
    return false;
}

inline bool IsDefaultExplorationAction(const PlacedAction& action) {
    if (action.domain != ActionDomain::Exploration)
        return false;
    if (const auto* free_state = std::get_if<FreeStyleState>(&action.request))
        return IsStandByName(free_state->name);
    if (const auto* anim = std::get_if<AnimatorState>(&action.request))
        return IsStandByName(anim->name);
    if (const auto* npc = std::get_if<NpcMotion>(&action.request)) {
        if (npc->package)
            return IsStandByName(npc->package->action_key);
    }
    return false;
}
} // namespace hksr::framework
