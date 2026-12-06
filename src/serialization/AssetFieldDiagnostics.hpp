#pragma once
#include <algorithm>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace hksr::framework::detail {
inline void ReportUnknownFields(const nlohmann::json &object, std::string_view section,
                                std::initializer_list<std::string_view> known,
                                std::vector<std::string> *ignored) {
    if (!ignored || !object.is_object())
        return;
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (std::find(known.begin(), known.end(), it.key()) == known.end()) {
            auto field = std::string(section) + nlohmann::json(it.key()).dump();
            if (std::find(ignored->begin(), ignored->end(), field) == ignored->end())
                ignored->push_back(std::move(field));
        }
    }
}
}
