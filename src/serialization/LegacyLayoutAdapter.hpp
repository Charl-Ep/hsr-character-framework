#pragma once
#include <nlohmann/json.hpp>

namespace hksr::framework::detail {
// Isolated cross-version ingress adapter for historical v1/v2 scene layout JSON.
// Rewrites legacy documents in-place into Layout v3 JSON before the pure v3 codec
// validates and decodes them. Core layout types and runtime carry no v1/v2 state.
void MigrateLegacySceneLayoutJson(nlohmann::json& data);
} // namespace hksr::framework::detail
