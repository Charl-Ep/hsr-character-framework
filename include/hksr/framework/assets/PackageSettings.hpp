#pragma once
#include <cmath>
#include <string>
#include <variant>
#include <vector>

namespace hksr::framework {

enum class PackageSettingKind { Toggle, Slider, Choice };

// Value variant matching PackageSettingKind: Toggle=bool, Slider=float, Choice=std::string (option id).
using PackageSettingValue = std::variant<bool, float, std::string>;

struct PackageSettingChoiceOption {
    std::string id;
    std::string label;
    // Optional renderer roles enabled when this option is selected.
    std::vector<std::string> renderers;
    // Optional exploration footstep shoes_type applied when this option is selected.
    std::string shoes_type;
};

struct PackageSettingBlendShapeBinding {
    std::string positive; // required when bound
    std::string negative; // optional: drives negative_shape with -value when value < 0
};

struct PackageSettingDescription {
    std::string id;
    std::string label;
    std::string group;       // optional UI section header (empty = ungrouped)
    std::string description; // optional tooltip / muted hint
    PackageSettingKind kind = PackageSettingKind::Toggle;

    // Toggle
    bool default_toggle = true;
    std::vector<std::string> renderers;     // optional renderer roles enabled when toggle is true
    std::vector<std::string> off_renderers; // optional renderer roles enabled when toggle is false
    std::string shoes_type;                 // optional exploration shoes_type when toggle is true
    std::string off_shoes_type;             // optional exploration shoes_type when toggle is false

    // Slider
    float min_value = 0.f;
    float max_value = 100.f;
    float default_slider = 0.f;
    PackageSettingBlendShapeBinding blendshape; // optional: omit for pure parameter sliders

    // Choice
    std::vector<PackageSettingChoiceOption> options;
    std::string default_choice; // option id; defaults to options.front().id
};

struct PackageSettingChoiceView {
    std::string id;
    std::string label;
};

// Runtime snapshot state published to UI / HTTP / status.
struct PackageSettingState {
    std::string id;
    std::string label;
    std::string group;
    std::string description;
    PackageSettingKind kind = PackageSettingKind::Toggle;
    PackageSettingValue value = true;
    PackageSettingValue default_value = true;
    float min_value = 0.f;
    float max_value = 100.f;
    std::vector<PackageSettingChoiceView> options;
};

inline bool SamePackageSettingValue(const PackageSettingValue& a, const PackageSettingValue& b) {
    if (a.index() != b.index())
        return false;
    if (const auto* fa = std::get_if<float>(&a)) {
        const auto* fb = std::get_if<float>(&b);
        return std::abs(*fa - *fb) < 1e-4f;
    }
    return a == b;
}

inline float PackageSettingNumericValue(const PackageSettingState& state) {
    if (const auto* b = std::get_if<bool>(&state.value))
        return *b ? 1.f : 0.f;
    if (const auto* f = std::get_if<float>(&state.value))
        return *f;
    if (const auto* s = std::get_if<std::string>(&state.value)) {
        for (std::size_t i = 0; i < state.options.size(); ++i)
            if (state.options[i].id == *s)
                return static_cast<float>(i);
    }
    return 0.f;
}

} // namespace hksr::framework
