#include <hksr/framework/catalog/SourceCatalog.hpp>
#include <algorithm>
#include <stdexcept>
#include <string_view>
namespace hksr::framework {
namespace {
std::string_view PathBasename(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}
std::string ExtractTrailblazerNpcToken(std::string_view model_config) {
    const auto base = PathBasename(model_config);
    constexpr std::string_view kPrefix = "NPC_Avatar_";
    constexpr std::string_view kSuffix = "_Entity.json";
    if (base.size() <= kPrefix.size() + kSuffix.size())
        return {};
    if (base.substr(0, kPrefix.size()) != kPrefix || base.substr(base.size() - kSuffix.size()) != kSuffix)
        return {};
    const auto inner = base.substr(kPrefix.size(), base.size() - kPrefix.size() - kSuffix.size());
    for (const std::string_view marker : {"_PlayerBoy_", "_PlayerGirl_"}) {
        const auto pos = inner.rfind(marker);
        if (pos == std::string_view::npos)
            continue;
        const auto digits = inner.substr(pos + marker.size());
        if (!digits.empty() &&
            std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return c >= '0' && c <= '9'; }))
            return std::string(inner.substr(pos + 1));
    }
    return {};
}
}
BattleSourceChoice SourceCatalog::Battle(std::uint32_t avatar) const {
    BattleSourceChoice out;
    for (const auto& row : rows_.avatars.rows)
        if (row.avatar == avatar) {
            const auto same = std::find_if(out.candidates.begin(), out.candidates.end(), [&](const auto& p) {
                return p.character_config == row.character_config && p.prefab == row.prefab;
            });
            if (same == out.candidates.end())
                out.candidates.push_back(row);
        }
    if (out.candidates.size() > 1)
        out.status = SourceResolution::Ambiguous;
    else if (!out.candidates.empty() && !out.candidates[0].character_config.empty() &&
             !out.candidates[0].prefab.empty())
        out.status = SourceResolution::Ready;
    else if (!rows_.avatars.enumerated || !rows_.avatars.issues.empty())
        out.status = SourceResolution::Incomplete;
    return out;
}
std::vector<api::PlayerCatalogRow> SourceCatalog::PackageSources(const CharacterPackage& package) const {
    std::vector<api::PlayerCatalogRow> out;
    if (package.appearance)
        for (const auto& row : rows_.players.rows)
            if (row.character_config == package.appearance->character_config &&
                row.prefab == package.appearance->template_prefab)
                out.push_back(row);
    return out;
}
std::uint32_t SourceCatalog::ResolveNpcAvatarId(const api::NpcCatalogRow& npc) const {
    const auto token = ExtractTrailblazerNpcToken(npc.model_config);
    if (token.empty())
        return 0;
    const std::string expected_config = "LocalPlayer_" + token + "_Config.json";
    std::uint32_t avatar = 0;
    for (const auto& row : rows_.players.rows) {
        if (row.avatar == 0 || PathBasename(row.character_config) != expected_config)
            continue;
        if (avatar == 0)
            avatar = row.avatar;
        else if (avatar != row.avatar)
            return 0; // ambiguous official Avatar match
    }
    return avatar;
}
CharacterPackage SourceCatalog::ResolveNpcPackage(const api::NpcCatalogRow& npc) const {
    auto out = NpcPackage(npc);
    out.avatar_id = ResolveNpcAvatarId(npc);
    return out;
}
CharacterPackage SourceCatalog::NpcPackage(const api::NpcCatalogRow& npc) {
    CharacterPackage out;
    out.id = "official-npc:" + std::to_string(npc.id);
    out.display_name = out.id + " | " + npc.character_config;
    out.npc_id = npc.id;
    return out;
}
CharacterPackage SourceCatalog::PlayerPackage(const api::PlayerCatalogRow& player) {
    CharacterPackage out;
    out.id = "official-player:" + std::to_string(player.id) + ":" + std::to_string(player.enhanced) + ":" +
             std::to_string(player.skin);
    out.display_name = out.id + " | " + player.character_config;
    out.avatar_id = player.avatar;
    out.construction = ConstructionKind::StoryActor;
    out.appearance = Appearance{player.prefab, {}, player.character_config, player.character_config, ShapeData::None};
    return out;
}
CharacterPackage SourceCatalog::SkinPackage(const api::CharacterSkinStatus& skin) {
    CharacterPackage package;
    package.id = "official-skin:" + std::to_string(skin.skin_id);
    package.display_name = package.id;
    package.avatar_id = skin.avatar_id;
    package.construction = ConstructionKind::StoryActor;
    package.appearance =
        Appearance{skin.adventure_model, {}, skin.adventure_config, skin.adventure_config, ShapeData::None};
    return package;
}
CharacterPackage SourceCatalog::MonsterPackage(const api::MonsterCatalogRow& monster) {
    CharacterPackage out;
    out.id = "official-monster:" + std::to_string(monster.id);
    out.display_name = !monster.name.empty() ? monster.name : (out.id + " | " + monster.character_config);
    out.monster_id = monster.id;
    out.construction = ConstructionKind::BattleActor;
    return out;
}
BattlePresentation SourceCatalog::SkinPresentation(BattlePresentation result, const api::CharacterSkinStatus& skin) {
    if (result.model.character_config != skin.battle_config)
        throw std::invalid_argument("skin battle configuration differs from its selected Avatar source");
    result.model.model_path = skin.battle_model;
    result.model.event_files = skin.battle_event_files;
    return result;
}
BattlePresentation SourceCatalog::Presentation(const std::string& prefab, const std::string& character_config,
                                               const api::PresentationConfigInput& config) {
    if (config.path != character_config || prefab.empty())
        throw std::invalid_argument("presentation input does not match the selected official source");
    if (!config.event_files.available || !config.disabled_event_layers.available)
        throw std::invalid_argument("official presentation event inputs were not read");
    return {{prefab, config.event_files.values, config.disabled_event_layers.values, config.path},
            config.initial_state};
}
BattlePresentation SourceCatalog::Presentation(const api::AvatarCatalogRow& avatar,
                                               const api::PresentationConfigInput& config) {
    return Presentation(avatar.prefab, avatar.character_config, config);
}
SourcePreparation::SourcePreparation(api::CharacterCatalog rows, api::OfficialCatalog& api)
    : SourcePreparation(std::move(rows),
                        CatalogQueries{[&api](const auto& path) { return api.ReadPresentationConfig(path); },
                                       [&api](const auto& path) { return api.ReadAdventureExpressionSources(path); }}) {}
SourcePreparation::SourcePreparation(api::CharacterCatalog rows, CatalogQueries queries)
    : catalog_(std::move(rows)), queries_(std::move(queries)) {}
void SourcePreparation::Player(PlayerKey key) {
    result_ = {};
    player_.reset();
    monster_.reset();
    package_.reset();
    unsigned matches = 0;
    for (const auto& row : catalog_.Rows().players.rows)
        if (key.Matches(row)) {
            player_ = row;
            ++matches;
        }
    if (matches != 1) {
        player_.reset();
        result_.summary.finished = true;
        result_.summary.errors.push_back(matches ? "selected Player tuple is ambiguous"
                                                 : "selected Player tuple is absent");
    }
}
void SourcePreparation::Monster(std::uint32_t template_id) {
    result_ = {};
    player_.reset();
    monster_.reset();
    package_.reset();
    unsigned matches = 0;
    for (const auto& row : catalog_.Rows().monsters.rows)
        if (row.id == template_id) {
            monster_ = row;
            ++matches;
        }
    if (matches != 1) {
        monster_.reset();
        result_.summary.finished = true;
        result_.summary.errors.push_back(matches ? "selected MonsterTemplateID has multiple rows"
                                                 : "selected MonsterTemplateID is absent");
        return;
    }
    if (monster_->prefab.empty() || monster_->character_config.empty()) {
        monster_.reset();
        result_.summary.finished = true;
        result_.summary.errors.push_back("selected MonsterTemplate row has no prefab or Battle config");
    }
}
void SourcePreparation::Package(CharacterPackage package) {
    result_ = {};
    player_.reset();
    monster_.reset();
    if (package.source == SourceKind::Official && package.npc_id && !package.appearance && package.avatar_id == 0) {
        const api::NpcCatalogRow* matched = nullptr;
        unsigned count = 0;
        for (const auto& npc : catalog_.Rows().npcs.rows)
            if (npc.id == package.npc_id) {
                matched = &npc;
                ++count;
            }
        if (count == 1)
            package.avatar_id = catalog_.ResolveNpcAvatarId(*matched);
    }
    package_ = std::move(package);
    result_.summary.character = package_;
}
void SourcePreparation::Skin(std::shared_ptr<api::CharacterSkin> skin) {
    result_ = {};
    player_.reset();
    monster_.reset();
    package_.reset();
    if (!skin || !skin->Status().prepared || skin->Status().closed)
        throw std::invalid_argument("selected skin preparation failed");
    const auto& status = skin->Status();
    result_.skin = std::move(skin);
    result_.summary.character = SourceCatalog::SkinPackage(status);
    result_.summary.errors = status.errors;
}
void SourcePreparation::LoadPresentation(const std::string& prefab, const std::string& character_config) {
    auto found = presentations_.find(character_config);
    if (found == presentations_.end()) {
        api::PresentationConfigInput input;
        input.path = character_config;
        try {
            input = queries_.presentation(character_config);
        } catch (const std::exception& error) {
            input.event_files.error = input.disabled_event_layers.error = error.what();
        }
        found = presentations_.emplace(character_config, std::move(input)).first;
    }
    try {
        auto presentation = SourceCatalog::Presentation(prefab, character_config, found->second);
        if (result_.skin)
            presentation = SourceCatalog::SkinPresentation(std::move(presentation), result_.skin->Status());
        result_.summary.presentation = std::move(presentation);
    } catch (const std::exception& error) {
        result_.summary.errors.push_back(error.what());
    }
    result_.summary.finished = true;
}
void SourcePreparation::SelectBattle(std::uint32_t avatar) {
    result_.summary.battle = catalog_.Battle(avatar);
    if (result_.summary.battle.status != SourceResolution::Ready) {
        result_.summary.finished = true;
        return;
    }
    const auto& source = result_.summary.battle.candidates.front();
    LoadPresentation(source.prefab, source.character_config);
}
void SourcePreparation::SelectExpressions(const CharacterPackage& package) {
    if (!queries_.expressions || package.source != SourceKind::Official)
        return;
    std::string config_path;
    if (package.construction == ConstructionKind::StoryActor) {
        if (package.appearance)
            config_path = package.appearance->character_config;
    } else if (package.npc_id && !package.appearance) {
        for (const auto& npc : catalog_.Rows().npcs.rows)
            if (npc.id == package.npc_id) {
                config_path = npc.character_config;
                break;
            }
    }
    if (config_path.empty())
        return;
    auto found = expressions_.find(config_path);
    if (found == expressions_.end()) {
        api::AdventureExpressionSources sources;
        sources.path = config_path;
        try {
            sources = queries_.expressions(config_path);
        } catch (const std::exception& error) {
            sources.issues.push_back({-1, "AdventureExpressionSources", error.what()});
        }
        found = expressions_.emplace(config_path, std::move(sources)).first;
    }
    const auto& sources = found->second;
    if (package.construction == ConstructionKind::StoryActor) {
        if (!sources.clip_poses.empty()) {
            auto input = std::make_shared<ExpressionProfileInput>();
            for (const auto& clip : sources.clip_poses) {
                input->native.custom_full_poses.push_back({clip.id, clip.clip_path});
                input->choices.push_back({clip.id, clip.display_name.empty() ? clip.id : clip.display_name});
            }
            result_.summary.expression_profile = std::move(input);
        }
    } else if (sources.talk_emotion_asset.available && !sources.talk_emotion_asset.value.empty()) {
        auto input = std::make_shared<ExpressionProfileInput>();
        input->native.official_talk_asset = sources.talk_emotion_asset.value;
        result_.summary.expression_profile = std::move(input);
    }
}
void SourcePreparation::Advance() {
    if (result_.summary.finished)
        return;
    if (result_.skin) {
        if (result_.summary.character)
            SelectExpressions(*result_.summary.character);
        SelectBattle(result_.skin->Status().avatar_id);
        return;
    }
    if (package_) {
        if (package_->direct_visual) {
            result_.summary.finished = true;
            return;
        }
        SelectExpressions(*package_);
        auto players = catalog_.PackageSources(*package_);
        if (players.empty()) {
            result_.summary.finished = true;
            return;
        } // official NPC or custom package without a matching Player source
        const auto avatar = players.front().avatar;
        if (std::any_of(players.begin(), players.end(), [&](const auto& p) { return p.avatar != avatar; })) {
            result_.summary.errors.push_back("package resource pair has multiple Avatar identities");
            result_.summary.finished = true;
            return;
        }
        SelectBattle(avatar);
        return;
    }
    if (monster_) {
        result_.summary.character = SourceCatalog::MonsterPackage(*monster_);
        result_.summary.battle.status = SourceResolution::Ready;
        result_.summary.battle.candidates = {{0, monster_->character_config, monster_->prefab}};
        LoadPresentation(monster_->prefab, monster_->character_config);
        return;
    }
    if (!player_) {
        result_.summary.finished = true;
        return;
    }
    result_.summary.character = SourceCatalog::PlayerPackage(*player_);
    SelectExpressions(*result_.summary.character);
    SelectBattle(player_->avatar);
}
void SourcePreparation::InvalidateFailures(const std::vector<std::string>& presentations) {
    for (const auto& path : presentations)
        presentations_.erase(path);
}
PreparedSource SourcePreparation::Take() {
    auto result = std::move(result_);
    result_ = {};
    player_.reset();
    monster_.reset();
    package_.reset();
    return result;
}
}
