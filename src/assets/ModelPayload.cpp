#include <hksr/framework/assets/ModelPayload.hpp>
#include "RelativePath.hpp"
#include <hksr/framework/assets/SecondaryMotionAssets.hpp>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace hksr::framework {
ModelAssetInput LoadModelPayload(const std::filesystem::path& directory, const CharacterPackage& package,
                                 const AssetReadLog& log) {
    if (package.source != SourceKind::External || !package.appearance)
        throw std::invalid_argument("only external packages provide mesh payloads");
    const auto& appearance = *package.appearance;
    detail::RelativePath(appearance.asset_directory);
    const auto root = directory / std::filesystem::u8path(appearance.asset_directory);
    const auto manifest_path = root / "assets.json";
    std::ifstream manifest(manifest_path, std::ios::binary);
    if (!manifest)
        throw std::runtime_error("asset manifest open: " + manifest_path.u8string());
    const std::string text((std::istreambuf_iterator<char>(manifest)), {});
    ModelAssetInput out;
    out.shapes = appearance.shapes;
    const auto resolve_package_bundle = [&](const std::string& rel_path, const char* label) {
        detail::RelativePath(rel_path);
        const auto package_root = std::filesystem::weakly_canonical(directory);
        const auto bundle = std::filesystem::weakly_canonical(package_root / std::filesystem::u8path(rel_path));
        detail::RelativePath(bundle.lexically_relative(package_root).generic_u8string());
        if (!std::filesystem::is_regular_file(bundle))
            throw std::runtime_error(std::string(label) + " unavailable: " + bundle.u8string());
        return bundle.u8string();
    };
    if (!appearance.art_bundle.empty())
        out.local_art_bundle = resolve_package_bundle(appearance.art_bundle, "local Art bundle");
    if (package.UsesExplorationCarrier()) {
        auto resolved = package.controller;
        if (resolved.mode == api::ExplorationControllerMode::CustomBundle && !resolved.bundle_file.empty())
            resolved.bundle_file = resolve_package_bundle(resolved.bundle_file, "exploration controller bundle");
        for (auto& [slot, clip] : resolved.clip_overrides) {
            (void)slot;
            if (!clip.bundle_file.empty())
                clip.bundle_file = resolve_package_bundle(clip.bundle_file, "exploration clip override bundle");
        }
        out.exploration_controller = std::move(resolved);
    }
    std::vector<std::string> ignored_fields;
    auto report_ignored = [&](const std::filesystem::path& file) {
        for (const auto& field : ignored_fields)
            try {
                log("asset read: " + file.u8string() + " ignored unknown field " + field);
            } catch (...) {
                // A diagnostic sink does not determine whether the asset can be loaded.
            }
        ignored_fields.clear();
    };
    out.manifest = ParseAssetManifest(text, log ? &ignored_fields : nullptr);
    report_ignored(manifest_path);
    if (!out.manifest.secondary_motion_file.empty()) {
        const auto path = root / std::filesystem::u8path(out.manifest.secondary_motion_file);
        out.secondary_motion = LoadSecondaryMotion(path, log ? &ignored_fields : nullptr, &out.segment_contact);
        report_ignored(path);
    }
    for (const auto& d : out.manifest.meshes)
        out.meshes.push_back(LoadMeshData(root, d));
    if (out.manifest.materials == MaterialSource::Package) {
        out.materials = LoadMaterialAssets(root / std::filesystem::u8path(out.manifest.material_file));
        for (const auto& d : out.materials.textures) {
            detail::RelativePath(d.payload);
            const auto path = root / std::filesystem::u8path(d.payload);
            std::ifstream stream(path, std::ios::binary | std::ios::ate);
            if (!stream || d.payload_bytes > static_cast<std::uint64_t>((std::numeric_limits<std::int32_t>::max)()) ||
                stream.tellg() != static_cast<std::streamoff>(d.payload_bytes))
                throw std::runtime_error("texture payload length/open: " + path.u8string());
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(d.payload_bytes));
            stream.seekg(0);
            if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
                throw std::runtime_error("texture payload read: " + path.u8string());
            out.texture_payloads.push_back(std::move(bytes));
        }
    }
    return out;
}
}
