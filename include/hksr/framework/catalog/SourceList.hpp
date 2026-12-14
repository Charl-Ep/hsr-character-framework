#pragma once
#include <hksr/animation/OfficialCatalog.hpp>
#include <algorithm>
#include <map>
#include <sstream>
#include <tuple>

namespace hksr::framework {
// Presentation only: retain every row/variant, never decide source validity.
inline std::string SourceFile(const std::string& path) {
    const auto at = path.find_last_of("/\\");
    return path.substr(at == std::string::npos ? 0 : at + 1);
}
inline std::string SourceLabel(const api::NpcCatalogRow& row) {
    return std::to_string(row.id) + " | " + SourceFile(row.character_config);
}
inline std::string SourceLabel(const api::PlayerCatalogRow& row) {
    return std::to_string(row.id) + " [" + std::to_string(row.enhanced) + " " + std::to_string(row.skin) + "] | " +
           SourceFile(row.character_config);
}
inline std::string SourceFold(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return text;
}
inline bool SourceMatches(const std::string& text, const std::string& filter) {
    const auto haystack = SourceFold(text);
    std::istringstream words(SourceFold(filter));
    std::string word;
    while (words >> word)
        if (haystack.find(word) == std::string::npos)
            return false;
    return true;
}
inline std::vector<std::size_t> SourceIndices(const std::vector<api::NpcCatalogRow>& rows, const std::string& filter) {
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (SourceMatches(SourceLabel(rows[i]) + " " + rows[i].character_config + " " + rows[i].model_config, filter))
            result.push_back(i);
    std::stable_sort(result.begin(), result.end(), [&](auto a, auto b) { return rows[a].id < rows[b].id; });
    return result;
}
inline std::vector<std::size_t> SourceIndices(const std::vector<api::PlayerCatalogRow>& rows,
                                              const std::string& filter) {
    std::vector<std::size_t> result;
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (SourceMatches(SourceLabel(rows[i]) + " " + rows[i].character_config + " " + rows[i].prefab, filter))
            result.push_back(i);
    std::stable_sort(result.begin(), result.end(), [&](auto a, auto b) {
        return std::tie(rows[a].id, rows[a].enhanced, rows[a].skin) <
               std::tie(rows[b].id, rows[b].enhanced, rows[b].skin);
    });
    return result;
}
enum class MonsterRankFilter { All, Boss, Elite, Regular };
inline std::string SourceLabel(const api::MonsterCatalogRow& row) {
    return std::to_string(row.id) + " | " + SourceFile(row.character_config);
}
// Canonical non-activity Battle enemies: AtlasSortID > 0, non-empty prefab &
// config, deduplicated by TemplateGroupID (preferring id == group_id, then
// lowest id), ordered Bosses first (BigBoss -> LittleBoss -> Elite -> MinionLv2 -> Minion).
inline std::vector<std::size_t> CanonicalMonsterIndices(const std::vector<api::MonsterCatalogRow>& rows,
                                                        const std::string& filter = {},
                                                        MonsterRankFilter rank_filter = MonsterRankFilter::All) {
    std::map<std::uint32_t, std::size_t> best_by_group;
    std::vector<std::size_t> ungrouped;
    auto better = [&](std::size_t candidate, std::size_t current, std::uint32_t group_id) {
        const auto& a = rows[candidate];
        const auto& b = rows[current];
        const int a_exact = (a.id == group_id) ? 0 : 1;
        const int b_exact = (b.id == group_id) ? 0 : 1;
        return std::tie(a_exact, a.id) < std::tie(b_exact, b.id);
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        if (r.atlas_sort <= 0 || r.prefab.empty() || r.character_config.empty())
            continue;
        if (r.group_id == 0) {
            ungrouped.push_back(i);
            continue;
        }
        auto it = best_by_group.find(r.group_id);
        if (it == best_by_group.end())
            best_by_group.emplace(r.group_id, i);
        else if (better(i, it->second, r.group_id))
            it->second = i;
    }
    auto rank_matches = [&](api::MonsterRank r) {
        switch (rank_filter) {
        case MonsterRankFilter::All:
            return true;
        case MonsterRankFilter::Boss:
            return r == api::MonsterRank::BigBoss || r == api::MonsterRank::LittleBoss;
        case MonsterRankFilter::Elite:
            return r == api::MonsterRank::Elite;
        case MonsterRankFilter::Regular:
            return r == api::MonsterRank::MinionLv2 || r == api::MonsterRank::Minion ||
                   r == api::MonsterRank::Unknown;
        }
        return true;
    };
    std::vector<std::size_t> result;
    auto consider = [&](std::size_t idx) {
        const auto& r = rows[idx];
        if (!rank_matches(r.rank))
            return;
        if (!filter.empty() &&
            !SourceMatches(r.name + " " + r.camp_name + " " + SourceLabel(r) + " " + r.character_config + " " +
                               r.prefab,
                           filter))
            return;
        result.push_back(idx);
    };
    for (const auto& [grp, idx] : best_by_group)
        consider(idx);
    for (const auto idx : ungrouped)
        consider(idx);
    std::stable_sort(result.begin(), result.end(), [&](std::size_t a, std::size_t b) {
        const auto ra = static_cast<int>(rows[a].rank);
        const auto rb = static_cast<int>(rows[b].rank);
        if (ra != rb)
            return ra > rb; // BigBoss(5) -> LittleBoss(4) -> Elite(3) -> MinionLv2(2) -> Minion(1)
        return std::tie(rows[a].atlas_sort, rows[a].id) < std::tie(rows[b].atlas_sort, rows[b].id);
    });
    return result;
}
}
