#pragma once
#include <filesystem>
#include <hksr/model/ArtSecondaryMotion.hpp>
#include <hksr/model/SegmentContact.hpp>
#include <optional>
#include <string_view>

#include <vector>

namespace hksr::framework {
using SegmentContactChain = api::SegmentContactChain;
using SegmentContactAnchor = api::SegmentContactAnchor;
using SegmentContactBridge = api::SegmentContactBridge;
using SegmentContactInput = api::SegmentContactInput;
struct SegmentContactAsset {
    std::vector<SegmentContactInput> inputs;
    std::string error;
};
api::ArtSecondaryMotionInput ParseSecondaryMotion(std::string_view,
                                                  std::vector<std::string> *ignored_fields = nullptr,
                                                  SegmentContactAsset* segment_contact = nullptr);
api::ArtSecondaryMotionInput LoadSecondaryMotion(const std::filesystem::path &,
                                                 std::vector<std::string> *ignored_fields = nullptr,
                                                 SegmentContactAsset* segment_contact = nullptr);
} // namespace hksr::framework
