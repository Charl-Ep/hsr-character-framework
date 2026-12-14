#include <hksr/framework/assets/MaterialObjects.hpp>
#include <set>
#include <cmath>
#include <stdexcept>

namespace hksr::framework {
MaterialPreparation PrepareMaterial(api::OwnedUnityObjects& owner, const api::MaterialAccess& material,
                                    const api::ShaderAccess& shader, const api::TextureAccess& textures,
                                    void* allocated, void* source, const std::vector<TextureBindingInput>& inputs) {
    if (allocated && allocated == source)
        throw std::invalid_argument("source template cannot be adopted as the output material");
    MaterialPreparation r;
    r.owned = owner.Adopt(allocated);
    if (!owner.Status(r.owned).root.ready) {
        r.error = "material retention failed";
        return r;
    }
    if (!source) {
        r.error = "material needs an independent source template";
        return r;
    }
    r.initialize = material.InitializeCopy(allocated, source);
    if (!r.initialize.returned) {
        r.error = "material copy failed; owned object retained";
        return r;
    }
    if (inputs.empty()) {
        r.ready = true;
        return r;
    } // Template-only packages need no property queries.
    r.shader = shader.Inspect(allocated);
    std::set<std::int32_t> assigned;
    r.ready = true;
    for (const auto& input : inputs) {
        TextureBindingResult b;
        auto apply = [&]() {
            if (!input.managed_property_name) {
                b.error = "missing managed property name";
                return;
            }
            b.property_id = material.PropertyId(input.managed_property_name);
            if (!b.property_id.read.returned) {
                b.error = "property name resolution failed";
                return;
            }
            if (!assigned.insert(b.property_id.value).second) {
                b.error = "duplicate texture property assignment";
                return;
            }
            const api::ShaderProperty* found = nullptr;
            for (const auto& p : r.shader.properties)
                if (p.id.read.returned && p.id.value == b.property_id.value) {
                    if (found) {
                        b.error = "ambiguous shader property identity";
                        return;
                    }
                    found = &p;
                }
            if (!found) {
                b.error = r.shader.complete ? "property absent from shader"
                                            : "property unresolved in partial shader inspection";
                return;
            }
            if (!found->type.read.returned || found->type.value != 4) {
                b.error = "requested property is not a verified texture input";
                return;
            }
            if (input.texture) {
                b.texture_dimension = textures.Dimension(input.texture);
                if (!b.texture_dimension.read.returned || !found->texture_dimension.read.returned ||
                    b.texture_dimension.value != found->texture_dimension.value) {
                    b.error = "texture and shader dimensions do not match";
                    return;
                }
            }
            if (!std::isfinite(input.scale.x) || !std::isfinite(input.scale.y) || !std::isfinite(input.offset.x) ||
                !std::isfinite(input.offset.y)) {
                b.error = "non-finite texture transform";
                return;
            }
            b.texture = material.Texture(allocated, b.property_id.value, input.texture);
            b.scale = material.Scale(allocated, b.property_id.value, input.scale);
            b.offset = material.Offset(allocated, b.property_id.value, input.offset);
            b.ready = b.texture.returned && b.scale.returned && b.offset.returned;
            if (!b.ready)
                b.error = "one or more material texture writes failed";
        };
        apply();
        r.ready = r.ready && b.ready;
        r.bindings.push_back(std::move(b));
    }
    if (!r.ready)
        r.error = "material has unresolved texture bindings; not publishable";
    return r;
}

MaterialPreparation PrepareStandaloneMaterial(api::OwnedUnityObjects& owner, const api::MaterialAccess& material,
                                              const api::ShaderAccess& shader, const api::TextureAccess& textures,
                                              void* allocated, const StandaloneMaterialInput& input) {
    MaterialPreparation r;
    r.owned = owner.Adopt(allocated);
    if (!owner.Status(r.owned).root.ready) {
        r.error = "material retention failed";
        return r;
    }
    if (!input.shader) {
        r.error = "standalone material requires a resolved Shader";
        return r;
    }
    r.initialize = material.InitializeFromShader(allocated, input.shader);
    if (!r.initialize.returned) {
        r.error = "material shader construction failed; owned object retained";
        return r;
    }
    if (input.render_queue >= 0) {
        if (!material.SetRenderQueue(allocated, input.render_queue).returned) {
            r.error = "material renderQueue write failed";
            return r;
        }
    }
    for (void* kw : input.managed_keywords) {
        if (!kw || !material.EnableKeyword(allocated, kw).returned) {
            r.error = "material keyword enable failed";
            return r;
        }
    }
    for (void* pass : input.managed_disabled_passes) {
        if (!pass || !material.SetShaderPassEnabled(allocated, pass, false).returned) {
            r.error = "material shader pass disable failed";
            return r;
        }
    }
    r.shader = shader.Inspect(allocated);
    std::set<std::int32_t> assigned_textures;
    r.ready = true;
    for (const auto& prop : input.properties) {
        if (!prop.managed_name) {
            r.ready = false;
            r.error = "standalone material missing property name";
            return r;
        }
        const auto prop_id = material.PropertyId(prop.managed_name);
        if (!prop_id.read.returned) {
            r.ready = false;
            r.error = "standalone material property ID resolution failed";
            return r;
        }
        if (prop.kind == 4) {
            TextureBindingResult b;
            b.property_id = prop_id;
            auto apply_tex = [&]() {
                if (!assigned_textures.insert(prop_id.value).second) {
                    b.error = "duplicate texture property assignment";
                    return;
                }
                const api::ShaderProperty* found = nullptr;
                for (const auto& p : r.shader.properties)
                    if (p.id.read.returned && p.id.value == prop_id.value) {
                        found = &p;
                        break;
                    }
                if (found && found->type.read.returned && found->type.value != 4) {
                    b.error = "requested property is not a texture input";
                    return;
                }
                if (prop.texture && found && found->texture_dimension.read.returned) {
                    b.texture_dimension = textures.Dimension(prop.texture);
                    if (!b.texture_dimension.read.returned ||
                        b.texture_dimension.value != found->texture_dimension.value) {
                        b.error = "texture and shader dimensions do not match";
                        return;
                    }
                }
                if (!std::isfinite(prop.scale.x) || !std::isfinite(prop.scale.y) ||
                    !std::isfinite(prop.offset.x) || !std::isfinite(prop.offset.y)) {
                    b.error = "non-finite texture transform";
                    return;
                }
                b.texture = material.Texture(allocated, prop_id.value, prop.texture);
                b.scale = material.Scale(allocated, prop_id.value, prop.scale);
                b.offset = material.Offset(allocated, prop_id.value, prop.offset);
                b.ready = b.texture.returned && b.scale.returned && b.offset.returned;
                if (!b.ready)
                    b.error = "standalone material texture write failed";
            };
            apply_tex();
            r.ready = r.ready && b.ready;
            r.bindings.push_back(std::move(b));
        } else if (prop.kind == 0) {
            for (float v : prop.value)
                if (!std::isfinite(v)) {
                    r.ready = false;
                    r.error = "non-finite color property";
                    return r;
                }
            if (!material.SetColor(allocated, prop_id.value,
                                   {prop.value[0], prop.value[1], prop.value[2], prop.value[3]})
                     .returned) {
                r.ready = false;
                r.error = "standalone material SetColor failed";
                return r;
            }
        } else if (prop.kind == 1) {
            for (float v : prop.value)
                if (!std::isfinite(v)) {
                    r.ready = false;
                    r.error = "non-finite vector property";
                    return r;
                }
            if (!material.SetVector(allocated, prop_id.value,
                                    {prop.value[0], prop.value[1], prop.value[2], prop.value[3]})
                     .returned) {
                r.ready = false;
                r.error = "standalone material SetVector failed";
                return r;
            }
        } else if (prop.kind == 2 || prop.kind == 3) {
            if (!std::isfinite(prop.value[0])) {
                r.ready = false;
                r.error = "non-finite float property";
                return r;
            }
            if (!material.SetFloat(allocated, prop_id.value, prop.value[0]).returned) {
                r.ready = false;
                r.error = "standalone material SetFloat failed";
                return r;
            }
        } else if (prop.kind == 5) {
            if (!std::isfinite(prop.value[0])) {
                r.ready = false;
                r.error = "non-finite int property";
                return r;
            }
            if (!material.SetInt(allocated, prop_id.value, static_cast<std::int32_t>(std::lround(prop.value[0])))
                     .returned) {
                r.ready = false;
                r.error = "standalone material SetInt failed";
                return r;
            }
        }
    }
    if (!r.ready && r.error.empty())
        r.error = "standalone material has unresolved bindings; not publishable";
    return r;
}
}
