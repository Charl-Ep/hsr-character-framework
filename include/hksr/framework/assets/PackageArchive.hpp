#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace hksr::framework {

// Unified read-only view over either an unpacked character package directory or
// a .zip archive. Pure in-memory reads for JSON, meshes, textures, and binary
// tables; zero-copy byte-offset resolution for ZIP_STORED Unity AssetBundles
// with transparent cache-file fallback for deflated bundle entries.
class PackageArchive {
  public:
    PackageArchive();
    ~PackageArchive();
    PackageArchive(PackageArchive&&) noexcept;
    PackageArchive& operator=(PackageArchive&&) noexcept;

    // Accepts a character.json file, a package directory (auto-locating
    // character.json), or a .zip archive (with character.json at root or under
    // a single top-level directory).
    static PackageArchive Open(const std::filesystem::path& path);
    // Opens an arbitrary directory without requiring character.json (for tests
    // and direct sub-resource loading).
    static PackageArchive OpenDirectory(const std::filesystem::path& directory);

    bool IsZip() const noexcept;
    // Canonical path suitable for PackageLocator (either the .zip file or character.json).
    const std::filesystem::path& CanonicalLocator() const noexcept;
    // Relative path to the character descriptor inside the archive ("character.json").
    const std::string& DescriptorRelativePath() const noexcept;

    bool Exists(const std::string& relative_path) const;
    std::vector<std::uint8_t> ReadBytes(const std::string& relative_path) const;
    std::string ReadText(const std::string& relative_path) const;

    // Resolves a Unity AssetBundle inside the package. For directory packages
    // returns the canonical disk path with out_offset = 0. For ZIP_STORED
    // entries returns the canonical .zip path with out_offset set to the raw
    // entry data offset (zero disk extraction). For ZIP_DEFLATE entries extracts
    // only that small bundle into a deterministic temp cache file (out_offset = 0).
    std::string ResolveBundle(const std::string& relative_path, std::uint64_t& out_offset) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace hksr::framework
