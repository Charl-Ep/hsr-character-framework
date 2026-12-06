#include <hksr/framework/assets/ModelTargets.hpp>
#include <stdexcept>
#include <set>

namespace hksr::framework {
void* ModelTargets::Keep(api::ObjectResult value) {
    if (!value.call.returned || !value.object)
        throw std::runtime_error("object read/allocation did not return a non-null object");
    ids_.reserve(ids_.size() + 1);
    const auto id = roots_->Keep(value.object);
    ids_.push_back(id);
    if (!roots_->Status(id).ready)
        throw std::runtime_error("managed object could not be retained");
    return value.object;
}
ModelTargetReceipt ModelTargets::Discover(api::ManagedObjects& objects, const api::SceneObjects& scene,
                                          const api::ManagedArrays& arrays, const api::RendererAccess& renderers,
                                          const ModelAssetInput& input, void* instance_art, void* source_art,
                                          const api::VisualObjects* visuals) {
    const auto& manifest = input.manifest;
    ModelTargetReceipt out;
    if (started_ || closed_) {
        out.result.errors.push_back("target discovery epoch already used or closed");
        return out;
    }
    started_ = true;
    try {
        const auto names = AssetRendererRoles(manifest);
        if (!instance_art || !source_art)
            throw std::runtime_error("model art/source/roles are missing");
        Keep({{true, 0}, instance_art});
        if (source_art != instance_art)
            Keep({{true, 0}, source_art});
        out.art_transform = Keep(scene.Transform(instance_art));
        auto* type = Keep(api::ResolveVisualObjectType(objects, api::VisualObjectType::SkinnedMeshRenderer));
        std::vector<std::string> clone_sources(names.size());
        for (std::size_t i = 0; i < manifest.meshes.size(); ++i)
            clone_sources[i] = manifest.meshes[i].clone_from;

        const auto scan_names = [&](void* art, const char* side, const std::vector<std::string>& query) {
            std::vector<void*> wanted;
            wanted.reserve(query.size());
            for (const auto& name : query)
                wanted.push_back(Keep(objects.NewStringUtf8(name.c_str())));
            std::vector<std::vector<void*>> matches(wanted.size());
            try {
                auto* list = Keep(scene.Components(art, type, true));
                const auto count = arrays.Length(list);
                if (!count.read.returned || count.value < 0)
                    throw std::runtime_error(std::string(side) + ": component array length unavailable");
                std::set<void*> seen;
                for (std::int32_t i = 0; i < count.value; ++i) {
                    try {
                        const auto component = arrays.Get(list, i);
                        if (!component.call.returned)
                            throw std::runtime_error("component read failed");
                        if (!component.object || !seen.insert(component.object).second)
                            continue;
                        auto* name = Keep(scene.Name(component.object));
                        for (std::size_t role = 0; role < wanted.size(); ++role) {
                            const auto equal = scene.EqualNames(name, wanted[role]);
                            if (!equal.read.returned) {
                                out.result.errors.push_back(std::string(side) +
                                                            ": name comparison failed for " + query[role]);
                            } else if (equal.value)
                                matches[role].push_back(component.object);
                        }
                    } catch (const std::exception& e) {
                        out.result.errors.push_back(std::string(side) + " component " + std::to_string(i) + ": " +
                                                    e.what());
                    }
                }
            } catch (const std::exception& e) {
                out.result.errors.push_back(std::string(side) + ": " + e.what());
            }
            return matches;
        };

        std::set<std::string> roles;
        for (const auto& name : names)
            if (name.empty() || !roles.insert(name).second)
                throw std::runtime_error("renderer role is empty or duplicated in the package");

        auto targets = scan_names(instance_art, "instance", names);
        // Materialize derived renderers declared with clone_from when absent on instance_art.
        bool cloned_any = false;
        if (visuals) {
            std::vector<std::size_t> missing_clones;
            std::vector<std::string> needed_sources;
            for (std::size_t i = 0; i < names.size(); ++i)
                if (targets[i].empty() && !clone_sources[i].empty()) {
                    missing_clones.push_back(i);
                    needed_sources.push_back(clone_sources[i]);
                }
            if (!missing_clones.empty()) {
                const auto found_sources = scan_names(instance_art, "instance-clone-source", needed_sources);
                for (std::size_t k = 0; k < missing_clones.size(); ++k) {
                    const auto role = missing_clones[k];
                    if (found_sources[k].size() != 1) {
                        out.result.errors.push_back("instance: clone_from " + needed_sources[k] + " for " +
                                                    names[role] + " matches=" +
                                                    std::to_string(found_sources[k].size()));
                        continue;
                    }
                    try {
                        auto* source_go = Keep(visuals->GameObject(found_sources[k].front()));
                        auto* source_tr = Keep(scene.Transform(source_go));
                        const auto parent_res = visuals->ParentTransform(source_tr);
                        void* parent_tr = (parent_res.call.returned && parent_res.object) ? Keep(parent_res)
                                                                                          : out.art_transform;
                        auto* cloned_go = Keep(visuals->CloneUnderParent(source_go, parent_tr, false));
                        auto* new_name = Keep(objects.NewStringUtf8(names[role].c_str()));
                        if (!visuals->SetName(cloned_go, new_name).returned)
                            throw std::runtime_error("failed to name cloned renderer");
                        cloned_any = true;
                    } catch (const std::exception& e) {
                        out.result.errors.push_back("instance: clone " + names[role] + ": " + e.what());
                    }
                }
            }
        }
        if (cloned_any)
            targets = scan_names(instance_art, "instance", names);

        for (std::size_t role = 0; role < names.size(); ++role)
            if (targets[role].size() != 1)
                out.result.errors.push_back("instance: " + names[role] +
                                            " matches=" + std::to_string(targets[role].size()));

        std::vector<std::string> source_queries = names;
        auto sources = source_art == instance_art ? targets : scan_names(source_art, "source", source_queries);
        if (source_art != instance_art) {
            std::vector<std::size_t> fallback_roles;
            std::vector<std::string> fallback_names;
            for (std::size_t role = 0; role < names.size(); ++role)
                if (sources[role].empty() && !clone_sources[role].empty()) {
                    fallback_roles.push_back(role);
                    fallback_names.push_back(clone_sources[role]);
                }
            if (!fallback_roles.empty()) {
                const auto fallback_hits = scan_names(source_art, "source-clone", fallback_names);
                for (std::size_t k = 0; k < fallback_roles.size(); ++k)
                    sources[fallback_roles[k]] = fallback_hits[k];
            }
            for (std::size_t role = 0; role < names.size(); ++role)
                if (sources[role].size() != 1)
                    out.result.errors.push_back("source: " + names[role] +
                                                " matches=" + std::to_string(sources[role].size()));
        }

        for (std::size_t role = 0; role < names.size(); ++role) {
            if (targets[role].size() != 1 || sources[role].size() != 1)
                continue;
            try {
                auto* materials = Keep(renderers.Materials(sources[role].front()));
                // Fresh meshes do not consume a source mesh. Do not require a
                // getter or an unrelated source topology for that path.
                void *mesh = nullptr;
                if (role < manifest.meshes.size() && input.shapes == ShapeData::MatchingTemplate)
                    mesh = Keep(renderers.Mesh(sources[role].front()));
                void *originals = nullptr;
                if (role >= manifest.meshes.size())
                    originals = source_art == instance_art ? materials
                                                           : Keep(renderers.Materials(targets[role].front()));
                out.targets.push_back({names[role], targets[role].front(), mesh, materials, originals});
            } catch (const std::exception &e) {
                out.result.errors.push_back(names[role] + ": " + e.what());
            }
        }
        out.result.complete = out.result.errors.empty() && out.targets.size() == names.size();
    } catch (const std::exception &e) {
        out.result.errors.push_back(e.what());
    }
    // A partial discovery is diagnostic only, never a usable replacement set.
    if (!out.result.complete)
        out.targets.clear();
    return out;
}
BindingResult ModelTargets::Close() {
    closed_ = true;
    BindingResult out;
    out.complete = true;
    for (auto& id : ids_) {
        if (!id)
            continue;
        const auto released = roots_->Release(id);
        if (released.complete) {
            roots_->Forget(id);
            id = 0;
        } else {
            out.complete = false;
            out.errors.push_back("target discovery GC root release unresolved");
        }
    }
    return out;
}
}
