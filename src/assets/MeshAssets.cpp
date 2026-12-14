#include <hksr/framework/assets/MeshAssets.hpp>
#include <hksr/framework/assets/PackageArchive.hpp>
#include "RelativePath.hpp"
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>

namespace hksr::framework {
std::vector<std::string> AssetRendererRoles(const AssetManifest &in) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    const auto add = [&](const std::string &role) {
        if (role.empty() || role.find('\0') != std::string::npos || !seen.insert(role).second)
            throw std::invalid_argument("renderer role missing/duplicate");
        out.push_back(role);
    };
    for (const auto &mesh : in.meshes)
        add(mesh.renderer);
    for (const auto &role : in.material_only_roles)
        add(role.renderer);
    if (out.empty())
        throw std::invalid_argument("external asset package has no roles");
    return out;
}
std::vector<MaterialSlotSource> MaterialSlots(const AssetManifest &in) {
    AssetRendererRoles(in);
    std::vector<MaterialSlotSource> out;
    for (std::size_t role = 0; role < in.meshes.size(); ++role) {
        const auto &mesh = in.meshes[role];
        if (mesh.submeshes.empty() || (!mesh.material_template_slots.empty() &&
                                       mesh.material_template_slots.size() != mesh.submeshes.size()))
            throw std::invalid_argument("material template mapping must match output submeshes");
        for (std::size_t slot = 0; slot < mesh.submeshes.size(); ++slot)
            out.push_back({role, slot, role,
                           mesh.material_template_slots.empty() ? slot : mesh.material_template_slots[slot]});
    }
    for (std::size_t i = 0; i < in.material_only_roles.size(); ++i) {
        const auto &material = in.material_only_roles[i];
        if (material.slots.empty())
            throw std::invalid_argument("material-only slots are empty");
        std::set<std::uint32_t> seen;
        for (auto slot : material.slots) {
            if (!seen.insert(slot).second)
                throw std::invalid_argument("material-only slot duplicated");
            const auto role = in.meshes.size() + i;
            out.push_back({role, slot, role, slot});
        }
    }
    return out;
}
namespace {
void Need(bool value, const char* message) {
    if (!value)
        throw std::invalid_argument(message);
}
template <class T> std::vector<T> Read(const std::filesystem::path& file, std::size_t count) {
    const auto expected = count * sizeof(T);
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    if (!stream || stream.tellg() != static_cast<std::streamoff>(expected))
        throw std::runtime_error("mesh channel byte length/open: " + file.u8string());
    stream.seekg(0);
    std::vector<T> output(count);
    if (!stream.read(reinterpret_cast<char*>(output.data()), static_cast<std::streamsize>(expected)))
        throw std::runtime_error("mesh channel read: " + file.u8string());
    return output;
}
template <class T>
std::vector<T> ReadArchive(const PackageArchive& archive, const std::string& rel_path, std::size_t count) {
    const auto expected = count * sizeof(T);
    const auto raw = archive.ReadBytes(rel_path);
    if (raw.size() != expected)
        throw std::runtime_error("mesh channel byte length mismatch: " + rel_path);
    std::vector<T> output(count);
    if (expected)
        std::memcpy(output.data(), raw.data(), expected);
    return output;
}
} // namespace
MeshData LoadMeshData(const std::filesystem::path& asset_root, const MeshDescription& mesh) {
    static_assert(sizeof(BoneWeights) == 32 && sizeof(float) == 4);
    // Keep the loader usable directly by a runtime, not only via JSON parsing.
    detail::RelativePath(mesh.directory);
    Need(mesh.vertex_count && mesh.index_count && !mesh.bone_paths.empty(), "empty mesh input");
    const auto root = asset_root / std::filesystem::u8path(mesh.directory);
    MeshData out;
    out.positions = Read<std::array<float, 3>>(root / "position.buf", mesh.vertex_count);
    out.normals = Read<std::array<float, 3>>(root / "normal.buf", mesh.vertex_count);
    out.tangents = Read<std::array<float, 4>>(root / "tangent.buf", mesh.vertex_count);
    out.colors = Read<std::array<std::uint8_t, 4>>(root / "color.buf", mesh.vertex_count);
    out.uv0 = Read<std::array<float, 2>>(root / "uv0.buf", mesh.vertex_count);
    if (mesh.uv1)
        out.uv1 = Read<std::array<float, 2>>(root / "uv1.buf", mesh.vertex_count);
    out.bone_weights = Read<BoneWeights>(root / "bone-weights.buf", mesh.vertex_count);
    out.indices = Read<std::uint16_t>(root / "indices.buf", mesh.index_count);
    out.bindposes = Read<std::array<float, 16>>(root / "bindposes.buf", mesh.bone_paths.size());
    ValidateMeshData(mesh, out);
    return out;
}
MeshData LoadMeshData(const PackageArchive& archive, const std::string& asset_directory, const MeshDescription& mesh) {
    static_assert(sizeof(BoneWeights) == 32 && sizeof(float) == 4);
    detail::RelativePath(asset_directory);
    detail::RelativePath(mesh.directory);
    Need(mesh.vertex_count && mesh.index_count && !mesh.bone_paths.empty(), "empty mesh input");
    const std::string base = asset_directory + "/" + mesh.directory + "/";
    MeshData out;
    out.positions = ReadArchive<std::array<float, 3>>(archive, base + "position.buf", mesh.vertex_count);
    out.normals = ReadArchive<std::array<float, 3>>(archive, base + "normal.buf", mesh.vertex_count);
    out.tangents = ReadArchive<std::array<float, 4>>(archive, base + "tangent.buf", mesh.vertex_count);
    out.colors = ReadArchive<std::array<std::uint8_t, 4>>(archive, base + "color.buf", mesh.vertex_count);
    out.uv0 = ReadArchive<std::array<float, 2>>(archive, base + "uv0.buf", mesh.vertex_count);
    if (mesh.uv1)
        out.uv1 = ReadArchive<std::array<float, 2>>(archive, base + "uv1.buf", mesh.vertex_count);
    out.bone_weights = ReadArchive<BoneWeights>(archive, base + "bone-weights.buf", mesh.vertex_count);
    out.indices = ReadArchive<std::uint16_t>(archive, base + "indices.buf", mesh.index_count);
    out.bindposes = ReadArchive<std::array<float, 16>>(archive, base + "bindposes.buf", mesh.bone_paths.size());
    ValidateMeshData(mesh, out);
    return out;
}
void ValidateMeshData(const MeshDescription& mesh, const MeshData& out) {
    const auto max = static_cast<std::size_t>((std::numeric_limits<std::int32_t>::max)());
    Need(mesh.vertex_count && mesh.vertex_count <= max && mesh.index_count && mesh.index_count <= max &&
             !mesh.bone_paths.empty() && mesh.bone_paths.size() <= max && !mesh.submeshes.empty() &&
             mesh.submeshes.size() <= max,
         "mesh counts outside native contract");
    Need(out.positions.size() == mesh.vertex_count && out.normals.size() == mesh.vertex_count &&
             out.tangents.size() == mesh.vertex_count && out.colors.size() == mesh.vertex_count &&
             out.uv0.size() == mesh.vertex_count && out.uv1.size() == (mesh.uv1 ? mesh.vertex_count : 0) &&
             out.bone_weights.size() == mesh.vertex_count && out.indices.size() == mesh.index_count &&
             out.bindposes.size() == mesh.bone_paths.size(),
         "mesh channel count mismatch");
    std::uint32_t first = 0;
    for (const auto range : mesh.submeshes) {
        Need(range.first_index == first && range.index_count && range.index_count % 3 == 0 &&
                 range.index_count <= mesh.index_count - first,
             "mesh submesh triangle range");
        first += range.index_count;
    }
    Need(first == mesh.index_count, "mesh submeshes must cover indices");
    for (const auto index : out.indices)
        Need(index < mesh.vertex_count, "index outside supplied vertex stream");
    for (const auto& vertex : out.bone_weights)
        for (std::size_t i = 0; i < 4; ++i)
            Need(std::isfinite(vertex.weights[i]) && vertex.weights[i] >= 0 && vertex.indices[i] >= 0 &&
                     static_cast<std::size_t>(vertex.indices[i]) < mesh.bone_paths.size(),
                 "skin weight/palette reference");
    const auto finite = [](const auto& channel) {
        for (const auto& element : channel)
            for (const auto value : element)
                Need(std::isfinite(value), "nonfinite mesh channel");
    };
    finite(out.positions);
    finite(out.normals);
    finite(out.tangents);
    finite(out.uv0);
    finite(out.uv1);
    finite(out.bindposes);
}
} // namespace hksr::framework
