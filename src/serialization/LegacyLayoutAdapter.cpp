#include "LegacyLayoutAdapter.hpp"
#include <stdexcept>
#include <string>

namespace hksr::framework::detail {
namespace {
void Need(bool value, const char* message) {
    if (!value)
        throw std::invalid_argument(message);
}
} // namespace

void MigrateLegacySceneLayoutJson(nlohmann::json& data) {
    if (!data.is_object())
        return;
    const auto format = data.find("format");
    const auto version = data.find("version");
    if (format == data.end() || *format != "hksr.scene-layout" || version == data.end() ||
        !version->is_number_integer())
        return;
    const auto v = version->get<std::int64_t>();
    if (v != 1 && v != 2)
        return;

    if (const auto chars = data.find("characters"); chars != data.end() && chars->is_array()) {
        for (auto& item : *chars) {
            if (!item.is_object())
                continue;
            if (v == 1) {
                Need(!item.contains("expression_selection"), "expression selection requires layout version 2+");
                if (const auto src = item.find("source");
                    src != item.end() && src->is_object() && src->value("kind", std::string{}) == "package")
                    throw std::invalid_argument("package source requires layout version 2+");
            }
            const auto ensure_settings = [&]() -> nlohmann::json& {
                auto it = item.find("package_settings");
                if (it == item.end())
                    return item["package_settings"] = nlohmann::json::object();
                Need(it->is_object(), "package_settings must be an object");
                return *it;
            };
            if (const auto parts = item.find("hidden_model_parts"); parts != item.end()) {
                Need(parts->is_array(), "hidden_model_parts must be an array");
                if (!parts->empty()) {
                    auto& settings = ensure_settings();
                    for (const auto& entry : *parts) {
                        Need(entry.is_string(), "hidden_model_parts entry must be a string");
                        const auto key = entry.get<std::string>();
                        if (!key.empty() && !settings.contains(key))
                            settings[key] = false;
                    }
                }
                item.erase(parts);
            }
            if (const auto morphs = item.find("model_morph_weights"); morphs != item.end()) {
                Need(morphs->is_object(), "model_morph_weights must be an object");
                if (!morphs->empty()) {
                    auto& settings = ensure_settings();
                    for (const auto& [k, val] : morphs->items()) {
                        if (!k.empty() && val.is_number() && !settings.contains(k))
                            settings[k] = val;
                    }
                }
                item.erase(morphs);
            }
        }
    }
    data["version"] = 3;
}
} // namespace hksr::framework::detail
