#include <hksr/framework/assets/ModelPayload.hpp>
#include <hksr/framework/assets/ArchetypeAssets.hpp>
#include <hksr/framework/assets/PackageArchive.hpp>
#include "RelativePath.hpp"
#include <hksr/framework/assets/SecondaryMotionAssets.hpp>
#include <limits>
#include <stdexcept>

namespace hksr::framework {
namespace {
std::string JoinRelative(const std::string& base, const std::string& child) {
    if (base.empty())
        return child;
    return base + "/" + child;
}
} // namespace

ModelAssetInput LoadModelPayload(const PackageArchive& archive, const CharacterPackage& package,
                                 const AssetReadLog& log, const std::filesystem::path& assets_root_in) {
    if (package.source != SourceKind::External || !package.appearance)
        throw std::invalid_argument("only external packages provide mesh payloads");
    const auto& appearance = *package.appearance;
    detail::RelativePath(appearance.asset_directory);
    const std::string manifest_rel = JoinRelative(appearance.asset_directory, "assets.json");
    const std::string text = archive.ReadText(manifest_rel);
    ModelAssetInput out;
    out.shapes = appearance.shapes;
    if (!appearance.art_bundle.empty()) {
        std::uint64_t offset = 0;
        out.local_art_bundle = archive.ResolveBundle(appearance.art_bundle, offset);
    }
    if (package.UsesExplorationCarrier()) {
        auto resolved = package.controller;
        if (resolved.mode == api::ExplorationControllerMode::CustomBundle && !resolved.bundle_file.empty()) {
            std::uint64_t offset = 0;
            resolved.bundle_file = archive.ResolveBundle(resolved.bundle_file, offset);
            resolved.bundle_offset = offset;
        }
        for (auto& [slot, clip] : resolved.clip_overrides) {
            (void)slot;
            if (!clip.bundle_file.empty()) {
                std::uint64_t offset = 0;
                clip.bundle_file = archive.ResolveBundle(clip.bundle_file, offset);
                clip.bundle_offset = offset;
            }
        }
        out.exploration_controller = std::move(resolved);
    }
    std::vector<std::string> ignored_fields;
    auto report_ignored = [&](const std::string& file) {
        for (const auto& field : ignored_fields)
            try {
                log("asset read: " + file + " ignored unknown field " + field);
            } catch (...) {
                // A diagnostic sink does not determine whether the asset can be loaded.
            }
        ignored_fields.clear();
    };
    out.manifest = ParseAssetManifest(text, log ? &ignored_fields : nullptr);
    report_ignored(manifest_rel);
    if (appearance.independent_art && !out.manifest.standalone_materials)
        throw std::invalid_argument("schema 3 independent_art requires model assets schema 4 (standalone materials)");
    if (!out.manifest.secondary_motion_file.empty()) {
        const std::string sm_rel = JoinRelative(appearance.asset_directory, out.manifest.secondary_motion_file);
        const std::string sm_text = archive.ReadText(sm_rel);
        out.secondary_motion = ParseSecondaryMotion(sm_text, log ? &ignored_fields : nullptr, &out.segment_contact);
        report_ignored(sm_rel);
    }
    if (!out.manifest.pose_drivers_file.empty()) {
        const std::string pd_rel = JoinRelative(appearance.asset_directory, out.manifest.pose_drivers_file);
        const std::string pd_text = archive.ReadText(pd_rel);
        out.pose_drivers = ParsePoseDrivers(pd_text, log ? &ignored_fields : nullptr);
        report_ignored(pd_rel);
    }
    for (const auto& d : out.manifest.meshes) {
        if (!d.bundle_file.empty()) {
            const std::string bundle_rel = JoinRelative(appearance.asset_directory, d.bundle_file);
            ResolvedMeshBundle resolved;
            resolved.file = archive.ResolveBundle(bundle_rel, resolved.offset);
            resolved.asset = d.bundle_asset;
            out.meshes.emplace_back();
            out.mesh_bundles.push_back(std::move(resolved));
        } else {
            out.meshes.push_back(LoadMeshData(archive, appearance.asset_directory, d));
            out.mesh_bundles.push_back(std::nullopt);
        }
    }
    if (out.manifest.materials == MaterialSource::Package) {
        const std::string mat_rel = JoinRelative(appearance.asset_directory, out.manifest.material_file);
        out.materials = DecodeMaterialAssets(archive.ReadBytes(mat_rel));
        for (const auto& d : out.materials.textures) {
            detail::RelativePath(d.payload);
            const std::string tex_rel = JoinRelative(appearance.asset_directory, d.payload);
            auto bytes = archive.ReadBytes(tex_rel);
            if (d.payload_bytes > static_cast<std::uint64_t>((std::numeric_limits<std::int32_t>::max)()) ||
                bytes.size() != static_cast<std::size_t>(d.payload_bytes))
                throw std::runtime_error("texture payload length mismatch: " + tex_rel);
            out.texture_payloads.push_back(std::move(bytes));
        }
    }
    if (appearance.independent_art) {
        const auto assets_root = assets_root_in.empty() ? GetArchetypeAssetsRoot() : assets_root_in;
        api::ArtAssemblyInput art;
        art.art_name = package.id + "_Art";
        art.skeleton = ParseSkeletonNodes(archive.ReadText(appearance.skeleton_file));
        if (!appearance.avatar_bundle.empty()) {
            art.avatar_bundle_file = archive.ResolveBundle(appearance.avatar_bundle, art.avatar_bundle_offset);
            art.avatar_asset_address = appearance.avatar_asset;
        } else {
            if (assets_root.empty())
                throw std::runtime_error("archetype assets root not configured for independent_art avatar");
            const auto avatar_path = ArchetypeAvatarBundlePath(assets_root, package.archetype);
            if (!std::filesystem::is_regular_file(avatar_path))
                throw std::runtime_error("archetype avatar bundle unavailable: " + avatar_path.u8string());
            art.avatar_bundle_file = avatar_path.u8string();
            art.avatar_bundle_offset = 0;
            art.avatar_asset_address = appearance.avatar_asset;
        }
        ArchetypeDefaults defaults;
        if (!assets_root.empty()) {
            const auto def_path = ArchetypeDefaultsJsonPath(assets_root, package.archetype);
            if (std::filesystem::is_regular_file(def_path))
                defaults = LoadArchetypeDefaults(assets_root, package.archetype);
        }
        if (!appearance.components_file.empty())
            MergeArtComponentsOverlay(defaults, archive.ReadText(appearance.components_file));
        art.face_animator_path = defaults.face_animator_path;
        art.look_at = std::move(defaults.look_at);
        art.capsule_occlusion = std::move(defaults.capsule_occlusion);
        art.emo_eye = std::move(defaults.emo_eye);
        for (const auto& mesh : out.manifest.meshes) {
            api::ArtRendererSpec r;
            r.name = mesh.renderer;
            r.parent_path = mesh.parent_path;
            r.root_bone_path = mesh.root_bone_path;
            r.layer = mesh.layer;
            r.shadow_casting_mode = mesh.shadow_casting_mode;
            r.receive_shadows = mesh.receive_shadows;
            r.light_probe_usage = mesh.light_probe_usage;
            r.update_when_offscreen = mesh.update_when_offscreen;
            r.quality = mesh.quality;
            r.has_local_bounds = mesh.has_local_bounds;
            r.bounds_center = mesh.bounds_center;
            r.bounds_extents = mesh.bounds_extents;
            art.renderers.push_back(std::move(r));
        }
        out.independent_art = std::move(art);
    }
    return out;
}

ModelAssetInput LoadModelPayload(const std::filesystem::path& directory, const CharacterPackage& package,
                                 const AssetReadLog& log) {
    const auto archive = PackageArchive::OpenDirectory(directory);
    return LoadModelPayload(archive, package, log);
}
}
