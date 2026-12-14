#pragma once
#include <hksr/entity/EntityCreationTypes.hpp>
#include "NpcActionPackage.hpp"
#include <cstdint>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework {
enum class SourceKind { Official, External };
enum class CarrierKind { Inherited, Exploration, DirectVisual };
enum class ShapeData { None, MatchingTemplate };
enum class ConstructionKind { MapNpc, StoryActor, BattleActor };
enum class AppearanceRoot { UniqueAnimator, Prefab };
struct DirectVisualSource {
    std::string freestyle_character, freestyle_config;
    bool UsesIndependentClips() const { return freestyle_character.empty(); }
};
struct ExpressionProfileDescription;
struct LocalInteraction;
struct Appearance {
    std::string template_prefab;
    std::string asset_directory;
    std::string character_config;
    std::string weapon_config;
    ShapeData shapes = ShapeData::None;
    AppearanceRoot visual_root = AppearanceRoot::UniqueAnimator;
    std::optional<api::VisualActorCapsule> body_collider;
    std::string art_bundle;
    // Schema 3 pure-code independent Art assembly (zero template_prefab).
    bool independent_art = false;
    std::string skeleton_file;
    std::string components_file;
    std::string avatar_bundle;
    std::string avatar_asset;
};
inline std::string BuiltinArchetypeActionPackageId(api::ExplorationArchetype archetype) {
    return std::string("official-") + api::ExplorationArchetypeName(archetype) + "-npc-actions";
}
struct CharacterPackage {
    std::string id, display_name;
    std::uint32_t npc_id = 0;
    SourceKind source = SourceKind::Official;
    std::optional<Appearance> appearance;
    // Selected official Avatar identity (also resolved for Trailblazer official
    // NPCs whose dynamic outfit assembly requires an explicit gender/path ID).
    std::uint32_t avatar_id = 0;
    // Selected official MonsterTemplateID for standalone Battle enemy actors.
    std::uint32_t monster_id = 0;
    ConstructionKind construction = ConstructionKind::MapNpc;
    std::vector<std::string> action_packages;
    bool action_packages_set = false;
    std::string actions_file;
    std::shared_ptr<const ExpressionProfileDescription> expression_profile;
    std::optional<DirectVisualSource> direct_visual;
    std::shared_ptr<const LocalInteraction> local_interaction;
    NpcActionTransitions action_transitions;
    CarrierKind carrier = CarrierKind::Inherited;
    api::ExplorationArchetype archetype = api::ExplorationArchetype::Girl;
    api::ExplorationControllerConfig controller = {};
    std::string shoes_type;
    std::optional<api::Position3> foot_scale;
    bool UsesIndependentClips() const { return direct_visual && direct_visual->UsesIndependentClips(); }
    bool UsesExplorationCarrier() const { return carrier == CarrierKind::Exploration; }
    std::optional<std::string> ImplicitArchetypeActionPackage() const {
        if (UsesExplorationCarrier() && !action_packages_set)
            return BuiltinArchetypeActionPackageId(archetype);
        return std::nullopt;
    }
};
// File-format parsing only. No game calls, pointers, hook or diagnostic state.
CharacterPackage ParseCharacterPackage(std::string_view json);
}
