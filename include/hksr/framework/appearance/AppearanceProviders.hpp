#pragma once
#include <hksr/model/ModelServices.hpp>
#include <hksr/unity/RendererAccess.hpp>
#include <hksr/unity/UnityObjectResources.hpp>

namespace hksr::framework {
// The appearance pipeline combines three independently bound SDK capabilities.
struct AppearanceProviders {
    std::shared_ptr<const api::ModelServices> models;
    api::RendererAccess renderers;
    std::shared_ptr<const api::UnityObjectResources> objects;
};
}
