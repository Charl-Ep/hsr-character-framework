#pragma once
#include <hksr/framework/assets/CharacterPackage.hpp>
#include <hksr/framework/assets/ModelPayload.hpp>
#include <hksr/framework/assets/MeshObjects.hpp>
#include <hksr/framework/assets/MaterialObjects.hpp>
#include <hksr/framework/assets/TextureObjects.hpp>
#include <hksr/framework/assets/ReferenceArrays.hpp>
#include <hksr/framework/assets/RendererBindings.hpp>
#include <hksr/managed/ManagedObjects.hpp>
#include <hksr/model/MaterialConsumerDrain.hpp>
#include <hksr/unity/LocalAssetBundle.hpp>
#include <hksr/unity/SceneObjects.hpp>

namespace hksr::framework {
// Resolved once by the host. No addresses, class offsets or character-specific
// rules are embedded in this consumer. Services outlive synchronous Prepare.
struct ModelAssetServices {
    api::ManagedObjects& objects;
    const api::MeshAccess& mesh;
    const api::MeshSkinning& skinning;
    const api::MeshTemplateAccess& mesh_templates;
    const api::TextureAccess& texture;
    const api::MaterialAccess& material;
    const api::ShaderAccess& shader;
    const api::ManagedArrays& arrays;
    const api::HierarchyAccess& hierarchy;
};
struct ModelRendererTarget {
    std::string role;
    void* renderer = nullptr; // this model epoch, never the player's renderer
    void* template_mesh = nullptr;
    void *template_materials = nullptr; // independent source Material[]
    void *instance_materials = nullptr; // material-only preserves unselected slots
};
struct PreparedMeshBinding {
    std::string role;
    void* renderer = nullptr;
    void* mesh = nullptr;
};
struct ModelAssetReceipt {
    std::vector<MeshPreparation> meshes;
    std::vector<PreparedMeshBinding> mesh_bindings;
    std::vector<TexturePreparation> textures;
    std::vector<MaterialPreparation> materials;
    std::vector<BonePalettePreparation> palettes;
    std::vector<ReferenceArrayPreparation> material_arrays;
    BindingResult result;
};
// One model epoch's private resources. Prepare constructs the full payload but
// does not change renderers. Apply publishes once; BeforeModelRelease restores
// all references before pooling; Close then drains native destruction and GC.
// Never discard this owner on a partial failure. No engine calls in destructor.
class ModelAssets {
  public:
    ModelAssets(api::RendererAccess, std::shared_ptr<const api::UnityObjectResources>);
    ModelAssets(const ModelAssets&) = delete;
    ModelAssets& operator=(const ModelAssets&) = delete;
    ModelAssetReceipt Prepare(ModelAssetServices services, const ModelAssetInput& input,
                              void* rooted_instance_art_transform,
                              const std::vector<ModelRendererTarget>& rooted_targets,
                              const api::SceneObjects* scene = nullptr,
                              const api::LocalAssetBundle::Factory& bundles = {});
    BindingResult Apply();
    BindingResult BeforeModelRelease();
    BindingResult Detach(); // restore renderer references; keep GC/owned assets
    void SealWithoutRestore() noexcept;
    BindingResult ObserveReleasedRenderers();
    BindingResult Close();
    api::MaterialConsumerInput ConsumerInput(void *private_art) const;

  private:
    void* Keep(api::ObjectResult object);
    void* String(api::ManagedObjects& source, const std::string& text);
    std::unique_ptr<api::ManagedRoots> roots_;
    std::unique_ptr<api::OwnedUnityObjects> native_;
    RendererBindings bindings_;
    std::vector<api::ManagedRootId> root_ids_;
    api::MaterialConsumerInput consumers_;
    bool started_ = false, prepared_ = false, closing_ = false;
};
}
