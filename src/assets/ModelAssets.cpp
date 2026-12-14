#include <hksr/framework/assets/ModelAssets.hpp>
#include <hksr/unity/VisualObjects.hpp>
#include <map>
#include <algorithm>
#include <set>
#include <stdexcept>

namespace hksr::framework {
namespace {
void* Object(api::ObjectResult result) {
    if (!result.call.returned || !result.object)
        throw std::runtime_error("managed object operation did not return an object");
    return result.object;
}
}
ModelAssets::ModelAssets(api::RendererAccess renderers, std::shared_ptr<const api::UnityObjectResources> objects)
    : roots_(objects->CreateRoots()), native_(objects->CreateNativeObjects()),
      bindings_(std::move(renderers), std::move(objects)) {}
void* ModelAssets::Keep(api::ObjectResult object) {
    auto* value = Object(object);
    root_ids_.push_back(0);
    const auto id = roots_->Keep(value);
    root_ids_.back() = id;
    if (!roots_->Status(id).ready)
        throw std::runtime_error("managed asset input retention failed");
    return value;
}
void* ModelAssets::String(api::ManagedObjects& source, const std::string& text) {
    return Keep(source.NewStringUtf8(text.c_str()));
}
ModelAssetReceipt ModelAssets::Prepare(ModelAssetServices s, const ModelAssetInput& in, void* art,
                                       const std::vector<ModelRendererTarget>& targets,
                                       const api::SceneObjects* scene,
                                       const api::LocalAssetBundle::Factory& bundles) {
    if (started_ || closing_)
        throw std::logic_error("one ModelAssets owner describes one live model epoch");
    started_ = true;
    ModelAssetReceipt out;
    auto& errors = out.result.errors;
    try {
        const auto names = AssetRendererRoles(in.manifest);
        const auto mappings = MaterialSlots(in.manifest);
        if (!art || in.meshes.size() != in.manifest.meshes.size())
            throw std::invalid_argument("model asset/Art inputs incomplete");
        std::map<std::string, const ModelRendererTarget*> roles;
        std::set<void*> renderers;
        for (const auto& target : targets)
            if (!target.renderer || !roles.emplace(target.role, &target).second ||
                !renderers.insert(target.renderer).second)
                throw std::invalid_argument("model targets must identify unique roles and renderers");
        if (in.manifest.materials == MaterialSource::Package &&
            in.materials.textures.size() != in.texture_payloads.size())
            throw std::invalid_argument("texture description/payload count mismatch");
        std::map<std::pair<std::size_t, std::size_t>, const MaterialDescription*> descriptions;
        if (in.manifest.materials == MaterialSource::Package)
            for (const auto &material : in.materials.materials) {
                const bool selected = std::any_of(mappings.begin(), mappings.end(), [&](const auto &mapping) {
                    return mapping.output_role == material.renderer_role &&
                           mapping.output_slot == material.slot;
                });
                if (!selected ||
                    !descriptions.emplace(std::make_pair(material.renderer_role, material.slot), &material)
                         .second)
                    throw std::invalid_argument("material role/slot duplicate or not selected by manifest");
            }
        // These roots are input/scratch only; native resources have a separate
        // owner. A failure never conflates FreeHandle with Unity Destroy.
        auto* transform_type = Keep(api::ResolveVisualObjectType(s.objects, api::VisualObjectType::Transform));
        auto* material_type = Keep(api::ResolveVisualObjectType(s.objects, api::VisualObjectType::Material));
        std::vector<std::pair<void*, void*>> loaded_shader_entries;
        std::map<std::string, void*> resolved_shaders;
        if (in.manifest.standalone_materials) {
            if (!scene)
                throw std::invalid_argument("standalone materials require SceneObjects to match loaded shaders");
            auto* shader_type = Keep(api::ResolveVisualObjectType(s.objects, api::VisualObjectType::Shader));
            auto* shader_array = Keep(s.shader.FindLoadedAll(shader_type));
            const auto shader_count = s.arrays.Length(shader_array);
            if (!shader_count.read.returned || shader_count.value < 0)
                throw std::runtime_error("loaded shader enumeration failed");
            loaded_shader_entries.reserve(static_cast<std::size_t>(shader_count.value));
            for (int si = 0; si < shader_count.value; ++si) {
                const auto elem = s.arrays.Get(shader_array, si);
                if (!elem.call.returned || !elem.object)
                    continue;
                void* kept_shader = Keep(elem);
                const auto sname = scene->Name(kept_shader);
                if (sname.call.returned && sname.object)
                    loaded_shader_entries.emplace_back(kept_shader, Keep(sname));
            }
        }
        auto resolve_shader = [&](const std::string& shader_name) -> void* {
            if (auto it = resolved_shaders.find(shader_name); it != resolved_shaders.end())
                return it->second;
            void* target_name = String(s.objects, shader_name);
            for (const auto& [shader_obj, managed_name] : loaded_shader_entries) {
                const auto eq = scene->EqualNames(managed_name, target_name);
                if (eq.read.returned && eq.value) {
                    resolved_shaders.emplace(shader_name, shader_obj);
                    return shader_obj;
                }
            }
            throw std::runtime_error("loaded shader not found: " + shader_name);
        };
        std::vector<void*> textures(in.materials.textures.size(), nullptr);
        if (in.manifest.materials == MaterialSource::Package)
            for (std::size_t i = 0; i < textures.size(); ++i) {
                try {
                    auto* object = Object(api::AllocateVisualObject(s.objects, api::VisualObjectType::Texture2D));
                    auto result =
                        PrepareTexture(*native_, s.texture, object, in.materials.textures[i], in.texture_payloads[i]);
                    if (result.ready)
                        textures[i] = object;
                    else
                        errors.push_back("texture " + std::to_string(i) + ": " + result.error);
                    out.textures.push_back(std::move(result));
                } catch (const std::exception& e) {
                    errors.push_back("texture " + std::to_string(i) + ": " + e.what());
                }
            }
        std::vector<RendererOverride> replacements;
        for (std::size_t role = 0; role < names.size(); ++role) {
            const auto &name = names[role];
            const bool writes_mesh = role < in.manifest.meshes.size();
            try {
                const auto found = roles.find(name);
                if (found == roles.end())
                    throw std::runtime_error("no target for authored renderer role");
                const auto &target = *found->second;
                void *mesh_object = nullptr;
                void *bones = nullptr;
                bool mesh_ready = true, bones_ready = true;
                std::vector<void *> slots;
                if (writes_mesh) {
                    const auto &d = in.manifest.meshes[role];
                    MeshPreparation mesh;
                    const bool from_bundle =
                        role < in.mesh_bundles.size() && in.mesh_bundles[role].has_value();
                    if (from_bundle) {
                        const auto& spec = *in.mesh_bundles[role];
                        if (!bundles) {
                            mesh.error = "local asset bundle provider unavailable for mesh bundle";
                        } else {
                            auto bundle = bundles();
                            if (!bundle) {
                                mesh.error = "local asset bundle creation failed for mesh bundle";
                            } else {
                                struct BundleCloseGuard {
                                    api::LocalAssetBundle* target = nullptr;
                                    bool closed = false;
                                    void CloseNow() {
                                        if (target && !closed) {
                                            closed = true;
                                            target->Close();
                                        }
                                    }
                                    ~BundleCloseGuard() { CloseNow(); }
                                } close_guard{bundle.get()};
                                auto* mesh_type =
                                    Keep(api::ResolveVisualObjectType(s.objects, api::VisualObjectType::Mesh));
                                const auto loaded = spec.offset > 0
                                                        ? bundle->LoadAtOffset(spec.file, spec.offset, spec.asset, mesh_type)
                                                        : bundle->Load(spec.file, spec.asset, mesh_type);
                                if (!loaded.call.returned || !loaded.object) {
                                    mesh.error = "mesh bundle load failed: " + spec.asset;
                                } else {
                                    void* source_mesh = Keep(loaded);
                                    mesh.source_vertices = s.mesh_templates.VertexCount(source_mesh);
                                    mesh.source_shapes = s.mesh_templates.ShapeCount(source_mesh);
                                    mesh.clone = s.mesh_templates.Clone(source_mesh);
                                    if (!mesh.clone.call.returned || !mesh.clone.object) {
                                        mesh.error = "mesh bundle clone failed";
                                    } else if (mesh.clone.object == source_mesh) {
                                        mesh.error = "mesh bundle clone returned shared source";
                                    } else {
                                        mesh.owned = native_->Adopt(mesh.clone.object);
                                        if (!native_->Status(mesh.owned).root.ready) {
                                            mesh.error = "mesh bundle clone retention failed";
                                        } else {
                                            mesh_object = mesh.clone.object;
                                            mesh.result_shapes = s.mesh_templates.ShapeCount(mesh_object);
                                            const auto clone_verts = s.mesh_templates.VertexCount(mesh_object);
                                            if (d.vertex_count > 0 && clone_verts.read.returned &&
                                                clone_verts.value != static_cast<std::int32_t>(d.vertex_count)) {
                                                mesh.error = "mesh bundle vertex count mismatch";
                                            } else {
                                                mesh.ready = true;
                                            }
                                        }
                                    }
                                }
                                close_guard.CloseNow();
                            }
                        }
                    } else if (in.shapes == ShapeData::MatchingTemplate) {
                        mesh = PrepareTemplateMesh(*native_, s.mesh, s.skinning, s.mesh_templates,
                                                   target.template_mesh, d, in.meshes[role]);
                        mesh_object = mesh.clone.object;
                    } else {
                        mesh_object = Object(api::AllocateVisualObject(s.objects, api::VisualObjectType::Mesh));
                        mesh =
                            PrepareFreshMesh(*native_, s.mesh, s.skinning, mesh_object, d, in.meshes[role]);
                    }
                    mesh_ready = mesh.ready;
                    if (mesh_ready && mesh_object)
                        out.mesh_bindings.push_back({name, target.renderer, mesh_object});
                    out.meshes.push_back(std::move(mesh));
                    if (!mesh_ready)
                        errors.push_back(name + ": " + out.meshes.back().error);
                    std::vector<void *> paths;
                    for (const auto &path : d.bone_paths)
                        paths.push_back(String(s.objects, path));
                    auto palette =
                        PrepareBonePalette(*roots_, s.arrays, s.hierarchy, art, transform_type, paths);
                    if (palette.array.root)
                        root_ids_.push_back(palette.array.root);
                    bones = palette.array.array.object;
                    bones_ready = palette.ready;
                    if (!bones_ready)
                        errors.push_back(name + ": " + palette.error);
                    out.palettes.push_back(std::move(palette));
                    slots.resize(d.submeshes.size());
                } else {
                    if (!target.instance_materials)
                        throw std::runtime_error("material-only original slots unavailable");
                    const auto length = s.arrays.Length(target.instance_materials);
                    if (!length.read.returned || length.value < 0)
                        throw std::runtime_error("material-only original slot count unread");
                    slots.resize(static_cast<std::size_t>(length.value));
                    for (std::size_t slot = 0; slot < slots.size(); ++slot) {
                        auto original = s.arrays.Get(target.instance_materials, static_cast<int>(slot));
                        if (!original.call.returned)
                            throw std::runtime_error("material-only original slot unread");
                        slots[slot] = original.object ? Keep(original) : nullptr;
                    }
                }
                std::int32_t template_slot_count = 0;
                if (!in.manifest.standalone_materials) {
                    if (!target.template_materials)
                        throw std::runtime_error("independent material templates missing");
                    const auto count = s.arrays.Length(target.template_materials);
                    if (!count.read.returned || count.value < 0)
                        throw std::runtime_error("source material slots unavailable");
                    template_slot_count = count.value;
                }
                bool slots_ready = true;
                for (const auto &mapping : mappings) {
                    if (mapping.output_role != role)
                        continue;
                    const auto slot = mapping.output_slot;
                    try {
                        if (slot >= slots.size())
                            throw std::runtime_error("material output slot outside original renderer array");
                        if (in.manifest.standalone_materials) {
                            const auto md = descriptions.find({role, slot});
                            if (md == descriptions.end())
                                throw std::runtime_error("standalone material slot missing");
                            const auto& desc = *md->second;
                            if (desc.shader.empty())
                                throw std::runtime_error("standalone material shader name empty");
                            StandaloneMaterialInput input;
                            input.shader = resolve_shader(desc.shader);
                            input.render_queue = desc.render_queue;
                            for (const auto& kw : desc.keywords)
                                input.managed_keywords.push_back(String(s.objects, kw));
                            for (const auto& dp : desc.disabled_passes)
                                input.managed_disabled_passes.push_back(String(s.objects, dp));
                            for (const auto& prop : desc.properties) {
                                StandaloneMaterialProperty sp;
                                sp.managed_name = String(s.objects, prop.name);
                                sp.kind = prop.kind;
                                sp.value = prop.value;
                                if (prop.kind == 4) {
                                    if (prop.texture_index >= 0) {
                                        const auto index = static_cast<std::size_t>(prop.texture_index);
                                        if (index >= textures.size() || !textures[index])
                                            throw std::runtime_error("referenced package texture not ready");
                                        sp.texture = textures[index];
                                        consumers_.owned_texture_uses.push_back({prop.name, sp.texture});
                                    }
                                    sp.scale = {prop.scale_offset[0], prop.scale_offset[1]};
                                    sp.offset = {prop.scale_offset[2], prop.scale_offset[3]};
                                }
                                input.properties.push_back(std::move(sp));
                            }
                            auto* material =
                                Object(api::AllocateVisualObject(s.objects, api::VisualObjectType::Material));
                            auto prepared = PrepareStandaloneMaterial(*native_, s.material, s.shader, s.texture,
                                                                      material, input);
                            if (prepared.ready) {
                                slots[slot] = material;
                                consumers_.owned_materials.push_back(material);
                            } else {
                                slots_ready = false;
                                errors.push_back(name + " material " + std::to_string(slot) + ": " + prepared.error);
                            }
                            out.materials.push_back(std::move(prepared));
                        } else {
                            if (mapping.source_slot >= static_cast<std::size_t>(template_slot_count))
                                throw std::runtime_error("material template slot outside source array");
                            auto *source = Keep(
                                s.arrays.Get(target.template_materials, static_cast<int>(mapping.source_slot)));
                            std::vector<TextureBindingInput> bindings;
                            if (in.manifest.materials == MaterialSource::Package) {
                                const auto md = descriptions.find({role, slot});
                                if (md == descriptions.end())
                                    throw std::runtime_error("package material slot missing");
                                for (const auto &prop : md->second->properties)
                                    if (prop.kind == 4) {
                                        void *texture = nullptr;
                                        if (prop.texture_index >= 0) {
                                            const auto index = static_cast<std::size_t>(prop.texture_index);
                                            if (index >= textures.size() || !textures[index])
                                                throw std::runtime_error("referenced package texture not ready");
                                            texture = textures[index];
                                            consumers_.owned_texture_uses.push_back({prop.name, texture});
                                        }
                                        bindings.push_back({String(s.objects, prop.name),
                                                            texture,
                                                            {prop.scale_offset[0], prop.scale_offset[1]},
                                                            {prop.scale_offset[2], prop.scale_offset[3]}});
                                    }
                            }
                            if (in.manifest.materials == MaterialSource::Template) {
                                slots[slot] = source;
                            } else {
                                auto *material =
                                    Object(api::AllocateVisualObject(s.objects, api::VisualObjectType::Material));
                                auto prepared = PrepareMaterial(*native_, s.material, s.shader, s.texture, material,
                                                                source, bindings);
                                if (prepared.ready) {
                                    slots[slot] = material;
                                    consumers_.owned_materials.push_back(material);
                                } else {
                                    slots_ready = false;
                                    errors.push_back(name + " material " + std::to_string(slot) + ": " +
                                                     prepared.error);
                                }
                                out.materials.push_back(std::move(prepared));
                            }
                        }
                    } catch (const std::exception &e) {
                        slots_ready = false;
                        errors.push_back(name + " material " + std::to_string(slot) + ": " + e.what());
                    }
                }
                if (slots_ready) {
                    auto array = PrepareReferenceArray(*roots_, s.arrays, material_type, slots);
                    if (array.root)
                        root_ids_.push_back(array.root);
                    if (!array.ready)
                        errors.push_back(name + ": " + array.error);
                    if (mesh_ready && bones_ready && array.ready) {
                        replacements.push_back(
                            {target.renderer, mesh_object, array.array.object, bones, writes_mesh, true});
                        consumers_.renderers.push_back(target.renderer);
                    }
                    out.material_arrays.push_back(std::move(array));
                }
            } catch (const std::exception &e) {
                errors.push_back(name + ": " + e.what());
            }
        }
        // Publish only a complete model override. Collecting independent role
        // failures is not the same as displaying a half-official character.
        if (closing_)
            errors.push_back("model epoch ended during resource preparation");
        if (errors.empty())
            out.result = bindings_.Prepare(replacements);
        out.result.complete = out.result.errors.empty();
        prepared_ = out.result.complete;
    } catch (const std::exception &e) {
        errors.push_back(e.what());
        out.result.complete = false;
    }
    return out;
}
api::MaterialConsumerInput ModelAssets::ConsumerInput(void *art) const {
    auto out = consumers_;
    out.private_art = art;
    return out;
}
BindingResult ModelAssets::Apply() {
    if (!prepared_)
        throw std::logic_error("model assets not prepared");
    return bindings_.Apply();
}
BindingResult ModelAssets::BeforeModelRelease() {
    closing_ = true;
    return bindings_.BeforeModelRelease();
}
BindingResult ModelAssets::Detach() {
    closing_ = true;
    return bindings_.Restore();
}
void ModelAssets::SealWithoutRestore() noexcept {
    closing_ = true;
    bindings_.SealWithoutRestore();
}
BindingResult ModelAssets::ObserveReleasedRenderers() {
    return bindings_.ObserveReleasedRenderers();
}
BindingResult ModelAssets::Close() {
    auto result = Detach();
    if (!result.complete)
        return result; // still referenced; do NOT Destroy them
    const auto references = bindings_.Close();
    result.errors.insert(result.errors.end(), references.errors.begin(), references.errors.end());
    // Once renderer references are restored, GC-handle cleanup failures do not
    // make private native objects referenced again. Drain independent cleanup.
    for (const auto& state : native_->CloseAll())
        if (!state.complete)
            result.errors.push_back("native object " + std::to_string(state.id) + " destruction pending/unresolved");
    // Scratch arrays/strings may be freed after detachment even while native
    // destruction drains; OwnedUnityObjects retains its own independent roots.
    for (auto& id : root_ids_)
        if (id) {
            if (roots_->Release(id).complete) {
                roots_->Forget(id);
                id = 0;
            } else
                result.errors.push_back("asset input root " + std::to_string(id) + " release unresolved");
        }
    result.complete = result.errors.empty();
    return result;
}
}
