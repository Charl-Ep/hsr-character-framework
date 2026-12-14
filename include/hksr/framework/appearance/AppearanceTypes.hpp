#pragma once
#include <hksr/framework/assets/PackageSettings.hpp>
#include <string>
#include <cstdint>

namespace hksr::framework {
enum class VisualRoot { Prefab, UniqueAnimator };
struct SegmentContactStatus {
    bool bound = false;
    std::uint64_t frames = 0, contact_frames = 0;
    std::string error;
};
}
