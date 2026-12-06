#pragma once
#include <string>
#include <cstdint>

namespace hksr::framework {
enum class VisualRoot { Prefab, UniqueAnimator };
struct ModelPartVisibility {
    std::string renderer, label;
    bool visible = true;
};
struct SegmentContactStatus {
    bool bound = false;
    std::uint64_t frames = 0, contact_frames = 0;
    std::string error;
};
}
