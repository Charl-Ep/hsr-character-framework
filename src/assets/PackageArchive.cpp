#include <hksr/framework/assets/PackageArchive.hpp>
#include "RelativePath.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace hksr::framework {
namespace {

std::uint16_t ReadU16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(p[0]) | (static_cast<std::uint16_t>(p[1]) << 8);
}

std::uint32_t ReadU32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t ReadU64(const std::uint8_t* p) {
    return static_cast<std::uint64_t>(ReadU32(p)) | (static_cast<std::uint64_t>(ReadU32(p + 4)) << 32);
}

std::uint64_t Fnv1a64(std::string_view text, std::uint64_t seed = 14695981039346656037ULL) {
    std::uint64_t h = seed;
    for (unsigned char c : text) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

std::string NormalizeZipEntryName(std::string raw) {
    for (char& c : raw) {
        if (c == '\\')
            c = '/';
    }
    while (!raw.empty() && raw.front() == '/')
        raw.erase(raw.begin());
    return raw;
}

bool EndsWithZip(const std::filesystem::path& p) {
    std::string ext = p.extension().u8string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".zip";
}

// Clean RFC 1951 raw DEFLATE decompressor (stored + fixed Huffman + dynamic Huffman).
struct BitReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t byte_pos = 0;
    std::uint32_t bit_buf = 0;
    int bit_count = 0;

    std::uint32_t ReadBits(int n) {
        while (bit_count < n) {
            if (byte_pos >= size)
                throw std::runtime_error("unexpected end of deflate stream");
            bit_buf |= static_cast<std::uint32_t>(data[byte_pos++]) << bit_count;
            bit_count += 8;
        }
        const std::uint32_t mask = (n == 32) ? 0xFFFFFFFFu : ((1u << n) - 1u);
        const std::uint32_t val = bit_buf & mask;
        bit_buf >>= n;
        bit_count -= n;
        return val;
    }

    void AlignToByte() {
        const int skip = bit_count & 7;
        if (skip) {
            bit_buf >>= skip;
            bit_count -= skip;
        }
    }

    std::uint8_t ReadAlignedByte() {
        AlignToByte();
        if (bit_count >= 8) {
            const auto b = static_cast<std::uint8_t>(bit_buf & 0xFFu);
            bit_buf >>= 8;
            bit_count -= 8;
            return b;
        }
        if (byte_pos >= size)
            throw std::runtime_error("unexpected end of stored deflate block");
        return data[byte_pos++];
    }
};

struct HuffmanTree {
    static constexpr int kMaxBits = 15;
    std::array<int, kMaxBits + 1> count{};
    std::vector<int> symbols;

    void Build(const int* lengths, int num_symbols) {
        count.fill(0);
        for (int i = 0; i < num_symbols; ++i) {
            if (lengths[i] < 0 || lengths[i] > kMaxBits)
                throw std::runtime_error("invalid Huffman code length");
            if (lengths[i] > 0)
                ++count[lengths[i]];
        }
        std::array<int, kMaxBits + 1> offsets{};
        int total = 0;
        for (int bits = 1; bits <= kMaxBits; ++bits) {
            offsets[bits] = total;
            total += count[bits];
        }
        symbols.assign(static_cast<std::size_t>(total), 0);
        for (int sym = 0; sym < num_symbols; ++sym) {
            const int len = lengths[sym];
            if (len > 0)
                symbols[static_cast<std::size_t>(offsets[len]++)] = sym;
        }
    }

    int Decode(BitReader& br) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= static_cast<int>(br.ReadBits(1));
            const int c = count[len];
            if (code - c < first)
                return symbols[static_cast<std::size_t>(index + (code - first))];
            index += c;
            first = (first + c) << 1;
            code <<= 1;
        }
        throw std::runtime_error("invalid Huffman code in deflate stream");
    }
};

std::vector<std::uint8_t> InflateRaw(const std::uint8_t* src, std::size_t src_size, std::size_t expected_size) {
    static constexpr int kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                         31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr int kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                          2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr int kDistBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                          33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                          1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr int kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                           6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static constexpr int kCodeOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};

    BitReader br{src, src_size, 0, 0, 0};
    std::vector<std::uint8_t> out;
    if (expected_size > 0 && expected_size <= (std::size_t{256} << 20))
        out.reserve(expected_size);

    bool final_block = false;
    while (!final_block) {
        final_block = br.ReadBits(1) != 0;
        const std::uint32_t btype = br.ReadBits(2);
        if (btype == 0) {
            const std::uint16_t len = static_cast<std::uint16_t>(br.ReadAlignedByte()) |
                                      (static_cast<std::uint16_t>(br.ReadAlignedByte()) << 8);
            const std::uint16_t nlen = static_cast<std::uint16_t>(br.ReadAlignedByte()) |
                                       (static_cast<std::uint16_t>(br.ReadAlignedByte()) << 8);
            if (static_cast<std::uint16_t>(~len) != nlen)
                throw std::runtime_error("corrupt stored block length in deflate stream");
            for (std::uint16_t i = 0; i < len; ++i)
                out.push_back(br.ReadAlignedByte());
        } else if (btype == 1 || btype == 2) {
            HuffmanTree lit_tree, dist_tree;
            if (btype == 1) {
                int lit_lens[288];
                for (int i = 0; i <= 143; ++i) lit_lens[i] = 8;
                for (int i = 144; i <= 255; ++i) lit_lens[i] = 9;
                for (int i = 256; i <= 279; ++i) lit_lens[i] = 7;
                for (int i = 280; i <= 287; ++i) lit_lens[i] = 8;
                int dist_lens[32];
                for (int i = 0; i < 32; ++i) dist_lens[i] = 5;
                lit_tree.Build(lit_lens, 288);
                dist_tree.Build(dist_lens, 32);
            } else {
                const int hlit = static_cast<int>(br.ReadBits(5)) + 257;
                const int hdist = static_cast<int>(br.ReadBits(5)) + 1;
                const int hclen = static_cast<int>(br.ReadBits(4)) + 4;
                if (hlit > 286 || hdist > 30)
                    throw std::runtime_error("invalid dynamic Huffman header in deflate stream");
                int code_lens[19] = {};
                for (int i = 0; i < hclen; ++i)
                    code_lens[kCodeOrder[i]] = static_cast<int>(br.ReadBits(3));
                HuffmanTree code_tree;
                code_tree.Build(code_lens, 19);
                std::vector<int> all_lens(static_cast<std::size_t>(hlit + hdist), 0);
                int idx = 0;
                while (idx < hlit + hdist) {
                    const int sym = code_tree.Decode(br);
                    if (sym < 16) {
                        all_lens[static_cast<std::size_t>(idx++)] = sym;
                    } else if (sym == 16) {
                        if (idx == 0)
                            throw std::runtime_error("repeat code with no previous length");
                        const int rep = static_cast<int>(br.ReadBits(2)) + 3;
                        const int prev = all_lens[static_cast<std::size_t>(idx - 1)];
                        if (idx + rep > hlit + hdist)
                            throw std::runtime_error("Huffman length table overflow");
                        for (int r = 0; r < rep; ++r)
                            all_lens[static_cast<std::size_t>(idx++)] = prev;
                    } else if (sym == 17) {
                        const int rep = static_cast<int>(br.ReadBits(3)) + 3;
                        if (idx + rep > hlit + hdist)
                            throw std::runtime_error("Huffman zero run overflow");
                        idx += rep;
                    } else if (sym == 18) {
                        const int rep = static_cast<int>(br.ReadBits(7)) + 11;
                        if (idx + rep > hlit + hdist)
                            throw std::runtime_error("Huffman long zero run overflow");
                        idx += rep;
                    } else {
                        throw std::runtime_error("invalid code length symbol");
                    }
                }
                lit_tree.Build(all_lens.data(), hlit);
                dist_tree.Build(all_lens.data() + hlit, hdist);
            }
            for (;;) {
                const int sym = lit_tree.Decode(br);
                if (sym < 256) {
                    out.push_back(static_cast<std::uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else {
                    const int len_idx = sym - 257;
                    if (len_idx < 0 || len_idx >= 29)
                        throw std::runtime_error("invalid deflate length symbol");
                    const int match_len =
                        kLenBase[len_idx] + static_cast<int>(br.ReadBits(kLenExtra[len_idx]));
                    const int dist_sym = dist_tree.Decode(br);
                    if (dist_sym < 0 || dist_sym >= 30)
                        throw std::runtime_error("invalid deflate distance symbol");
                    const std::size_t dist = static_cast<std::size_t>(
                        kDistBase[dist_sym] + static_cast<int>(br.ReadBits(kDistExtra[dist_sym])));
                    if (dist == 0 || dist > out.size())
                        throw std::runtime_error("deflate back-reference outside output window");
                    for (int k = 0; k < match_len; ++k)
                        out.push_back(out[out.size() - dist]);
                }
            }
        } else {
            throw std::runtime_error("reserved deflate block type");
        }
    }
    return out;
}

struct ZipEntry {
    std::uint16_t method = 0;
    std::uint64_t comp_size = 0;
    std::uint64_t uncomp_size = 0;
    std::uint64_t local_header_offset = 0;
    std::uint64_t data_offset = 0;
    std::uint32_t crc32 = 0;
};

} // namespace

struct PackageArchive::Impl {
    bool is_zip = false;
    std::filesystem::path locator;
    std::filesystem::path root_dir;
    std::string descriptor_rel = "character.json";
    std::string zip_prefix;
    std::uint64_t zip_file_size = 0;
    std::map<std::string, ZipEntry> entries;

    std::string FullZipKey(const std::string& rel) const {
        detail::RelativePath(rel);
        std::string norm = NormalizeZipEntryName(rel);
        return zip_prefix.empty() ? norm : (zip_prefix + norm);
    }

    const ZipEntry& FindEntry(const std::string& rel) const {
        const std::string key = FullZipKey(rel);
        auto it = entries.find(key);
        if (it == entries.end())
            throw std::runtime_error("zip archive entry missing: " + key);
        return it->second;
    }

    void ParseZip(const std::filesystem::path& zip_path) {
        std::ifstream f(zip_path, std::ios::binary | std::ios::ate);
        if (!f)
            throw std::runtime_error("cannot open zip archive: " + zip_path.u8string());
        const auto end_pos = f.tellg();
        if (end_pos < 22)
            throw std::runtime_error("zip archive too small: " + zip_path.u8string());
        zip_file_size = static_cast<std::uint64_t>(end_pos);

        const std::size_t search_len = static_cast<std::size_t>(std::min<std::uint64_t>(zip_file_size, 65557));
        std::vector<std::uint8_t> tail(search_len);
        f.seekg(static_cast<std::streamoff>(zip_file_size - search_len));
        if (!f.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(search_len)))
            throw std::runtime_error("failed reading zip EOCD: " + zip_path.u8string());

        std::size_t eocd = std::string::npos;
        for (std::size_t i = search_len - 22;; --i) {
            if (ReadU32(tail.data() + i) == 0x06054B50u) {
                const std::uint16_t comment_len = ReadU16(tail.data() + i + 20);
                if (i + 22 + comment_len == search_len) {
                    eocd = i;
                    break;
                }
            }
            if (i == 0)
                break;
        }
        if (eocd == std::string::npos)
            throw std::runtime_error("zip end-of-central-directory signature not found: " + zip_path.u8string());

        std::uint64_t entry_count = ReadU16(tail.data() + eocd + 10);
        std::uint64_t cd_size = ReadU32(tail.data() + eocd + 12);
        std::uint64_t cd_offset = ReadU32(tail.data() + eocd + 16);

        // Handle ZIP64 EOCD locator if present immediately before EOCD.
        if ((entry_count == 0xFFFFu || cd_size == 0xFFFFFFFFu || cd_offset == 0xFFFFFFFFu) && eocd >= 20 &&
            ReadU32(tail.data() + eocd - 20) == 0x07064B50u) {
            const std::uint64_t z64_off = ReadU64(tail.data() + eocd - 12);
            std::uint8_t z64[56] = {};
            f.seekg(static_cast<std::streamoff>(z64_off));
            if (!f.read(reinterpret_cast<char*>(z64), sizeof(z64)) || ReadU32(z64) != 0x06064B50u)
                throw std::runtime_error("invalid ZIP64 EOCD record");
            entry_count = ReadU64(z64 + 32);
            cd_size = ReadU64(z64 + 40);
            cd_offset = ReadU64(z64 + 48);
        }

        if (cd_offset + cd_size > zip_file_size)
            throw std::runtime_error("zip central directory outside file bounds");

        std::vector<std::uint8_t> cd(static_cast<std::size_t>(cd_size));
        f.seekg(static_cast<std::streamoff>(cd_offset));
        if (!f.read(reinterpret_cast<char*>(cd.data()), static_cast<std::streamsize>(cd.size())))
            throw std::runtime_error("failed reading zip central directory");

        std::size_t pos = 0;
        for (std::uint64_t idx = 0; idx < entry_count; ++idx) {
            if (pos + 46 > cd.size() || ReadU32(cd.data() + pos) != 0x02014B50u)
                throw std::runtime_error("corrupt zip central directory header");
            const std::uint16_t method = ReadU16(cd.data() + pos + 10);
            const std::uint32_t crc = ReadU32(cd.data() + pos + 16);
            std::uint64_t comp = ReadU32(cd.data() + pos + 20);
            std::uint64_t uncomp = ReadU32(cd.data() + pos + 24);
            const std::uint16_t name_len = ReadU16(cd.data() + pos + 28);
            const std::uint16_t extra_len = ReadU16(cd.data() + pos + 30);
            const std::uint16_t comment_len = ReadU16(cd.data() + pos + 32);
            std::uint64_t local_off = ReadU32(cd.data() + pos + 42);
            if (pos + 46 + name_len + extra_len + comment_len > cd.size())
                throw std::runtime_error("zip central directory entry truncated");

            std::string name(reinterpret_cast<const char*>(cd.data() + pos + 46), name_len);
            // Parse ZIP64 extra field if any size/offset is sentinel.
            if (comp == 0xFFFFFFFFu || uncomp == 0xFFFFFFFFu || local_off == 0xFFFFFFFFu) {
                const std::uint8_t* ex = cd.data() + pos + 46 + name_len;
                std::size_t ep = 0;
                while (ep + 4 <= extra_len) {
                    const std::uint16_t tag = ReadU16(ex + ep);
                    const std::uint16_t sz = ReadU16(ex + ep + 2);
                    ep += 4;
                    if (ep + sz > extra_len)
                        break;
                    if (tag == 0x0001u) {
                        std::size_t zp = 0;
                        if (uncomp == 0xFFFFFFFFu && zp + 8 <= sz) { uncomp = ReadU64(ex + ep + zp); zp += 8; }
                        if (comp == 0xFFFFFFFFu && zp + 8 <= sz) { comp = ReadU64(ex + ep + zp); zp += 8; }
                        if (local_off == 0xFFFFFFFFu && zp + 8 <= sz) { local_off = ReadU64(ex + ep + zp); zp += 8; }
                    }
                    ep += sz;
                }
            }
            pos += 46 + name_len + extra_len + comment_len;

            name = NormalizeZipEntryName(std::move(name));
            if (name.empty() || name.back() == '/')
                continue;
            // Read local file header to obtain exact payload offset.
            std::uint8_t lfh[30] = {};
            if (local_off + 30 > zip_file_size)
                throw std::runtime_error("zip local header outside file bounds: " + name);
            f.seekg(static_cast<std::streamoff>(local_off));
            if (!f.read(reinterpret_cast<char*>(lfh), sizeof(lfh)) || ReadU32(lfh) != 0x04034B50u)
                throw std::runtime_error("corrupt zip local header: " + name);
            const std::uint16_t l_name = ReadU16(lfh + 26);
            const std::uint16_t l_extra = ReadU16(lfh + 28);
            const std::uint64_t data_off = local_off + 30 + l_name + l_extra;
            if (data_off + comp > zip_file_size)
                throw std::runtime_error("zip entry payload outside file bounds: " + name);
            entries[name] = ZipEntry{method, comp, uncomp, local_off, data_off, crc};
        }

        // Locate character.json either at archive root or inside a unique nested folder prefix.
        if (entries.count("character.json")) {
            zip_prefix.clear();
        } else {
            constexpr std::string_view kSuffix = "/character.json";
            std::vector<std::string> candidates;
            for (const auto& [name, _] : entries) {
                if (name.size() > kSuffix.size() &&
                    name.compare(name.size() - kSuffix.size(), kSuffix.size(), kSuffix) == 0) {
                    candidates.push_back(name.substr(0, name.size() - (kSuffix.size() - 1)));
                }
            }
            if (candidates.size() == 1) {
                zip_prefix = candidates.front();
            } else if (candidates.empty()) {
                throw std::runtime_error("zip archive does not contain character.json: " + zip_path.u8string());
            } else {
                throw std::runtime_error("zip archive contains multiple character.json files: " + zip_path.u8string());
            }
        }
    }
};

PackageArchive::PackageArchive() = default;
PackageArchive::~PackageArchive() = default;
PackageArchive::PackageArchive(PackageArchive&&) noexcept = default;
PackageArchive& PackageArchive::operator=(PackageArchive&&) noexcept = default;

PackageArchive PackageArchive::Open(const std::filesystem::path& path) {
    if (path.empty() ||
        path.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos)
        throw std::invalid_argument("package path is empty or contains NUL");
    const auto canonical = std::filesystem::canonical(path);
    if (!canonical.is_absolute())
        throw std::invalid_argument("package path is not absolute");

    PackageArchive out;
    out.impl_ = std::make_unique<Impl>();

    if (!std::filesystem::is_regular_file(canonical))
        throw std::invalid_argument("package descriptor is not an absolute regular file");

    if (EndsWithZip(canonical)) {
        out.impl_->is_zip = true;
        out.impl_->locator = canonical;
        out.impl_->ParseZip(canonical);
        return out;
    }

    out.impl_->is_zip = false;
    out.impl_->locator = canonical;
    out.impl_->root_dir = canonical.parent_path();
    out.impl_->descriptor_rel = canonical.filename().u8string();
    return out;
}

PackageArchive PackageArchive::OpenDirectory(const std::filesystem::path& directory) {
    if (directory.empty())
        throw std::invalid_argument("package directory path is empty");
    const auto canonical = std::filesystem::canonical(directory);
    if (!std::filesystem::is_directory(canonical))
        throw std::invalid_argument("path is not a directory: " + canonical.u8string());
    PackageArchive out;
    out.impl_ = std::make_unique<Impl>();
    out.impl_->is_zip = false;
    out.impl_->root_dir = canonical;
    out.impl_->locator = canonical / "character.json";
    out.impl_->descriptor_rel = "character.json";
    return out;
}

bool PackageArchive::IsZip() const noexcept { return impl_ && impl_->is_zip; }

const std::filesystem::path& PackageArchive::CanonicalLocator() const noexcept {
    static const std::filesystem::path empty;
    return impl_ ? impl_->locator : empty;
}

const std::string& PackageArchive::DescriptorRelativePath() const noexcept {
    static const std::string empty;
    return impl_ ? impl_->descriptor_rel : empty;
}

bool PackageArchive::Exists(const std::string& relative_path) const {
    if (!impl_)
        return false;
    detail::RelativePath(relative_path);
    if (impl_->is_zip)
        return impl_->entries.count(impl_->FullZipKey(relative_path)) != 0;
    const auto target = impl_->root_dir / std::filesystem::u8path(relative_path);
    std::error_code ec;
    return std::filesystem::is_regular_file(target, ec) && !ec;
}

std::vector<std::uint8_t> PackageArchive::ReadBytes(const std::string& relative_path) const {
    if (!impl_)
        throw std::logic_error("PackageArchive not opened");
    detail::RelativePath(relative_path);
    if (!impl_->is_zip) {
        const auto target = std::filesystem::weakly_canonical(impl_->root_dir / std::filesystem::u8path(relative_path));
        const auto rel = target.lexically_relative(impl_->root_dir).generic_u8string();
        detail::RelativePath(rel);
        std::ifstream f(target, std::ios::binary | std::ios::ate);
        if (!f)
            throw std::runtime_error("cannot open package file: " + target.u8string());
        const auto size = f.tellg();
        if (size < 0)
            throw std::runtime_error("cannot size package file: " + target.u8string());
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        f.seekg(0);
        if (!bytes.empty() && !f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
            throw std::runtime_error("cannot read package file: " + target.u8string());
        return bytes;
    }

    const auto& entry = impl_->FindEntry(relative_path);
    if (entry.method != 0 && entry.method != 8)
        throw std::runtime_error("unsupported zip compression method " + std::to_string(entry.method) + " for " +
                                 relative_path);
    std::ifstream f(impl_->locator, std::ios::binary);
    if (!f)
        throw std::runtime_error("cannot reopen zip archive: " + impl_->locator.u8string());
    std::vector<std::uint8_t> raw(static_cast<std::size_t>(entry.comp_size));
    f.seekg(static_cast<std::streamoff>(entry.data_offset));
    if (!raw.empty() && !f.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size())))
        throw std::runtime_error("failed reading zip entry payload: " + relative_path);
    if (entry.method == 0)
        return raw;
    auto inflated = InflateRaw(raw.data(), raw.size(), static_cast<std::size_t>(entry.uncomp_size));
    if (inflated.size() != entry.uncomp_size)
        throw std::runtime_error("inflated size mismatch for zip entry: " + relative_path);
    return inflated;
}

std::string PackageArchive::ReadText(const std::string& relative_path) const {
    const auto bytes = ReadBytes(relative_path);
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::string PackageArchive::ResolveBundle(const std::string& relative_path, std::uint64_t& out_offset) const {
    if (!impl_)
        throw std::logic_error("PackageArchive not opened");
    detail::RelativePath(relative_path);
    if (!impl_->is_zip) {
        const auto target = std::filesystem::weakly_canonical(impl_->root_dir / std::filesystem::u8path(relative_path));
        detail::RelativePath(target.lexically_relative(impl_->root_dir).generic_u8string());
        if (!std::filesystem::is_regular_file(target))
            throw std::runtime_error("package bundle unavailable: " + target.u8string());
        out_offset = 0;
        return target.u8string();
    }

    const auto& entry = impl_->FindEntry(relative_path);
    if (entry.method == 0) {
        // ZIP_STORED: Unity AssetBundle.LoadFromFile(zip_path, 0, data_offset) reads directly with zero disk copy.
        out_offset = entry.data_offset;
        return impl_->locator.u8string();
    }

    // ZIP_DEFLATE fallback: extract only this small bundle into a deterministic temp cache file.
    const auto bytes = ReadBytes(relative_path);
    std::ostringstream key;
    key << impl_->locator.generic_u8string() << "|" << impl_->zip_file_size << "|" << entry.crc32 << "|"
        << entry.uncomp_size << "|" << relative_path;
    const std::uint64_t hash = Fnv1a64(key.str());
    std::ostringstream fname;
    fname << std::hex << hash << ".bundle";
    const auto cache_dir = std::filesystem::temp_directory_path() / "hksr-zip-bundles";
    std::filesystem::create_directories(cache_dir);
    const auto cache_file = cache_dir / fname.str();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(cache_file, ec) || ec ||
        std::filesystem::file_size(cache_file, ec) != bytes.size()) {
        std::ofstream out(cache_file, std::ios::binary | std::ios::trunc);
        if (!out)
            throw std::runtime_error("cannot create temp cache for deflated zip bundle: " + cache_file.u8string());
        if (!bytes.empty())
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!out)
            throw std::runtime_error("failed writing temp cache for deflated zip bundle: " + cache_file.u8string());
    }
    out_offset = 0;
    return cache_file.u8string();
}

} // namespace hksr::framework
