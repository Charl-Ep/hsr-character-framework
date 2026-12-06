#include "UiPreferences.hpp"
#include <Windows.h>
#include <fstream>
#include <sstream>

namespace hksr::framework::ui {
bool ReadCameraPresentations(const std::filesystem::path& file) {
    return GetPrivateProfileIntW(L"presentation", L"camera_presentations", 0, file.c_str()) != 0;
}
bool WriteCameraPresentations(const std::filesystem::path& file, bool enabled) {
    return WritePrivateProfileStringW(L"presentation", L"camera_presentations", enabled ? L"1" : L"0", file.c_str()) !=
           FALSE;
}
FollowPolicy ReadFollowPolicy(const std::filesystem::path& file) {
    FollowPolicy out;
    out.allow_teleport = GetPrivateProfileIntW(L"follow", L"allow_teleport", 1, file.c_str()) != 0;
    out.no_teleport_in_camera = GetPrivateProfileIntW(L"follow", L"no_teleport_in_camera", 1, file.c_str()) != 0;
    out.keep_across_scene_teleport =
        GetPrivateProfileIntW(L"follow", L"keep_across_scene_teleport", 1, file.c_str()) != 0;
    out.auto_snap_off_navmesh = GetPrivateProfileIntW(L"follow", L"auto_snap_off_navmesh", 1, file.c_str()) != 0;
    out.avoid_target = GetPrivateProfileIntW(L"follow", L"avoid_target", 0, file.c_str()) != 0;
    return out;
}
bool WriteFollowPolicy(const std::filesystem::path& file, const FollowPolicy& p) {
    auto put = [&](const wchar_t* key, bool val) {
        return WritePrivateProfileStringW(L"follow", key, val ? L"1" : L"0", file.c_str()) != FALSE;
    };
    return put(L"allow_teleport", p.allow_teleport) && put(L"no_teleport_in_camera", p.no_teleport_in_camera) &&
           put(L"keep_across_scene_teleport", p.keep_across_scene_teleport) &&
           put(L"auto_snap_off_navmesh", p.auto_snap_off_navmesh) && put(L"avoid_target", p.avoid_target);
}
FollowFormationLibrary ReadFollowFormations(const std::filesystem::path& file) {
    try {
        std::ifstream input(file, std::ios::binary);
        if (!input)
            return DefaultFollowFormationLibrary();
        std::ostringstream buffer;
        buffer << input.rdbuf();
        return DecodeFollowFormations(buffer.str());
    } catch (...) {
        return DefaultFollowFormationLibrary();
    }
}
namespace {
bool AtomicWriteUtf8(const std::filesystem::path& file, const std::string& encoded) {
    try {
        const auto parent = file.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
        }
        auto tmp = file;
        tmp += L".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out)
                return false;
            out.write(encoded.data(), static_cast<std::streamsize>(encoded.size()));
            out.flush();
            if (!out.good())
                return false;
        }
        return MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
    } catch (...) {
        return false;
    }
}
} // namespace
bool WriteFollowFormations(const std::filesystem::path& file, const FollowFormationLibrary& library) {
    try {
        return AtomicWriteUtf8(file, EncodeFollowFormations(library));
    } catch (...) {
        return false;
    }
}
std::vector<ExternalPackageRecord> ReadExternalPackageHistory(const std::filesystem::path& file) {
    try {
        std::ifstream input(file, std::ios::binary);
        if (!input)
            return {};
        std::ostringstream buffer;
        buffer << input.rdbuf();
        return DecodeExternalPackageHistory(buffer.str());
    } catch (...) {
        return {};
    }
}
bool WriteExternalPackageHistory(const std::filesystem::path& file,
                                 const std::vector<ExternalPackageRecord>& records) {
    try {
        return AtomicWriteUtf8(file, EncodeExternalPackageHistory(records));
    } catch (...) {
        return false;
    }
}
}
