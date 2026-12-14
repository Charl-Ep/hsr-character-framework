#include <hksr/framework/assets/MaterialAssets.hpp>
#include "RelativePath.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace hksr::framework {
namespace {
// File records only. No pointer aliases escape parsing or survive a vector move.
#pragma pack(push, 1)
struct HeaderV2 {
    char magic[8];
    std::uint32_t version, textures, materials, keywords, properties, strings;
};
struct HeaderV3 {
    char magic[8];
    std::uint32_t version, textures, materials, keywords, disabled_passes, properties, strings;
};
struct TextureRecord {
    std::uint32_t name_offset, name_length, path_offset, path_length, width, height, format, mips;
    std::int32_t linear, filter, anisotropy;
    float mip_bias;
    std::int32_t wrap[3];
    std::uint64_t bytes;
    std::uint8_t unused_legacy_digest[32];
};
struct MaterialRecordV2 {
    std::uint32_t role, slot, name_offset, name_length, shader_offset, shader_length, keyword_start, keyword_count,
        property_start, property_count;
    std::int32_t queue;
};
struct MaterialRecordV3 {
    std::uint32_t role, slot, name_offset, name_length, shader_offset, shader_length, keyword_start, keyword_count,
        disabled_pass_start, disabled_pass_count, property_start, property_count;
    std::int32_t queue;
};
struct StringSpanRecord {
    std::uint32_t offset, length;
};
struct PropertyRecord {
    std::uint32_t offset, length;
    std::int32_t unused_legacy_id;
    std::uint32_t kind;
    float value[4];
    std::int32_t texture;
    float scale_offset[4];
};
#pragma pack(pop)
static_assert(sizeof(HeaderV2) == 32 && sizeof(HeaderV3) == 36 && sizeof(TextureRecord) == 100 &&
              sizeof(MaterialRecordV2) == 44 && sizeof(MaterialRecordV3) == 52 &&
              sizeof(StringSpanRecord) == 8 && sizeof(PropertyRecord) == 52);
void Need(bool value, const char* text) {
    if (!value)
        throw std::invalid_argument(text);
}
template <class T> T Read(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    Need(offset <= bytes.size() && sizeof(T) <= bytes.size() - offset, "material record outside file");
    T value;
    std::memcpy(&value, bytes.data() + offset, sizeof(T));
    return value;
}
void Range(std::uint32_t start, std::uint32_t count, std::uint32_t total) {
    Need(start <= total && count <= total - start, "material child range outside table");
}
}
MaterialAssets DecodeMaterialAssets(const std::vector<std::uint8_t>& bytes) {
    Need(bytes.size() >= sizeof(HeaderV2), "material file too small");
    const bool is_v3 = !std::memcmp(bytes.data(), "CPMAT03\0", 8);
    const bool is_v2 = !is_v3 && !std::memcmp(bytes.data(), "CPMAT02\0", 8);
    Need(is_v2 || is_v3, "unsupported material sample format");

    std::uint32_t n_textures = 0, n_materials = 0, n_keywords = 0, n_disabled = 0, n_properties = 0, n_strings = 0;
    std::size_t texture_start = 0;
    std::size_t material_record_size = 0;
    if (is_v3) {
        const auto h = Read<HeaderV3>(bytes, 0);
        Need(h.version == 3, "unsupported CPMAT03 version");
        n_textures = h.textures;
        n_materials = h.materials;
        n_keywords = h.keywords;
        n_disabled = h.disabled_passes;
        n_properties = h.properties;
        n_strings = h.strings;
        texture_start = sizeof(HeaderV3);
        material_record_size = sizeof(MaterialRecordV3);
    } else {
        const auto h = Read<HeaderV2>(bytes, 0);
        Need(h.version == 2, "unsupported CPMAT02 version");
        n_textures = h.textures;
        n_materials = h.materials;
        n_keywords = h.keywords;
        n_disabled = 0;
        n_properties = h.properties;
        n_strings = h.strings;
        texture_start = sizeof(HeaderV2);
        material_record_size = sizeof(MaterialRecordV2);
    }

    const std::size_t material_start = texture_start + std::size_t(n_textures) * sizeof(TextureRecord);
    const std::size_t keyword_start = material_start + std::size_t(n_materials) * material_record_size;
    const std::size_t disabled_start = keyword_start + std::size_t(n_keywords) * sizeof(StringSpanRecord);
    const std::size_t property_start = disabled_start + std::size_t(n_disabled) * sizeof(StringSpanRecord);
    const std::size_t string_start = property_start + std::size_t(n_properties) * sizeof(PropertyRecord);
    Need(string_start + n_strings == bytes.size(), "material file table spans");

    auto text = [&](std::uint32_t offset, std::uint32_t length) {
        Need(offset < n_strings && length < n_strings - offset && !bytes[string_start + offset + length],
             "material string span/terminator");
        const auto* data = reinterpret_cast<const char*>(bytes.data() + string_start + offset);
        Need(!std::memchr(data, 0, length), "embedded material string terminator");
        return std::string(data, length);
    };
    MaterialAssets output;
    output.textures.reserve(n_textures);
    for (std::size_t i = 0; i < n_textures; ++i) {
        const auto r = Read<TextureRecord>(bytes, texture_start + i * sizeof(TextureRecord));
        TextureDescription t;
        t.name = text(r.name_offset, r.name_length);
        t.payload = text(r.path_offset, r.path_length);
        detail::RelativePath(t.payload);
        constexpr auto max = std::numeric_limits<std::int32_t>::max();
        Need(r.width && r.width <= max && r.height && r.height <= max && r.mips && r.mips <= max && r.bytes &&
                 r.bytes <= max,
             "texture upload size outside engine Int32 range");
        Need(r.linear == 0 || r.linear == 1, "texture color space must be explicit");
        t.width = r.width;
        t.height = r.height;
        t.format = r.format;
        t.mip_count = r.mips;
        t.linear = r.linear != 0;
        t.filter = r.filter;
        t.anisotropy = r.anisotropy;
        t.mip_bias = r.mip_bias;
        t.payload_bytes = r.bytes;
        std::copy(std::begin(r.wrap), std::end(r.wrap), t.wrap.begin());
        output.textures.push_back(std::move(t));
    }
    output.materials.reserve(n_materials);
    for (std::size_t i = 0; i < n_materials; ++i) {
        std::uint32_t role = 0, slot = 0, name_off = 0, name_len = 0, shader_off = 0, shader_len = 0;
        std::uint32_t kw_start = 0, kw_count = 0, dp_start = 0, dp_count = 0, prop_start = 0, prop_count = 0;
        std::int32_t queue = -1;
        if (is_v3) {
            const auto r = Read<MaterialRecordV3>(bytes, material_start + i * sizeof(MaterialRecordV3));
            role = r.role; slot = r.slot; name_off = r.name_offset; name_len = r.name_length;
            shader_off = r.shader_offset; shader_len = r.shader_length;
            kw_start = r.keyword_start; kw_count = r.keyword_count;
            dp_start = r.disabled_pass_start; dp_count = r.disabled_pass_count;
            prop_start = r.property_start; prop_count = r.property_count;
            queue = r.queue;
        } else {
            const auto r = Read<MaterialRecordV2>(bytes, material_start + i * sizeof(MaterialRecordV2));
            role = r.role; slot = r.slot; name_off = r.name_offset; name_len = r.name_length;
            shader_off = r.shader_offset; shader_len = r.shader_length;
            kw_start = r.keyword_start; kw_count = r.keyword_count;
            prop_start = r.property_start; prop_count = r.property_count;
            queue = r.queue;
        }
        Range(kw_start, kw_count, n_keywords);
        Range(dp_start, dp_count, n_disabled);
        Range(prop_start, prop_count, n_properties);
        MaterialDescription m;
        m.renderer_role = role;
        m.slot = slot;
        m.name = text(name_off, name_len);
        m.shader = text(shader_off, shader_len);
        m.render_queue = queue;
        for (std::size_t j = 0; j < kw_count; ++j) {
            const auto k = Read<StringSpanRecord>(bytes, keyword_start + (kw_start + j) * sizeof(StringSpanRecord));
            m.keywords.push_back(text(k.offset, k.length));
        }
        for (std::size_t j = 0; j < dp_count; ++j) {
            const auto d = Read<StringSpanRecord>(bytes, disabled_start + (dp_start + j) * sizeof(StringSpanRecord));
            m.disabled_passes.push_back(text(d.offset, d.length));
        }
        for (std::size_t j = 0; j < prop_count; ++j) {
            const auto p = Read<PropertyRecord>(bytes, property_start + (prop_start + j) * sizeof(PropertyRecord));
            Need(p.texture >= -1 && (p.texture < 0 || static_cast<std::uint32_t>(p.texture) < n_textures),
                 "material texture index");
            MaterialProperty property;
            property.name = text(p.offset, p.length);
            property.kind = p.kind;
            property.texture_index = p.texture;
            std::copy(std::begin(p.value), std::end(p.value), property.value.begin());
            std::copy(std::begin(p.scale_offset), std::end(p.scale_offset), property.scale_offset.begin());
            m.properties.push_back(std::move(property));
        }
        output.materials.push_back(std::move(m));
    }
    return output;
}
MaterialAssets LoadMaterialAssets(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary | std::ios::ate);
    if (!stream)
        throw std::runtime_error("material file open: " + file.u8string());
    const auto size = stream.tellg();
    if (size < 0)
        throw std::runtime_error("material file size: " + file.u8string());
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    stream.seekg(0);
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), size))
        throw std::runtime_error("material file read: " + file.u8string());
    return DecodeMaterialAssets(bytes);
}
}
