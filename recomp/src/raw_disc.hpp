// Disc images read without a key: a plain ISO, a CISO file (a block map, then the blocks it keeps)
// and a WBFS file (one disc's sector table), as the disc they hold; and a Wii disc made with its
// partitions' encryption off (its header's byte 0x61, a development or homebrew disc: with byte 0x60
// too, without the hashes as well), whose game partition is then read straight from the disc.
// A retail Wii disc's partition is encrypted: that needs a key, and goes to the fallback.
// Header-only (inline): extract and identify both use it.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace qilin::raw_disc {

using FileRead = std::function<bool(uint64_t offset, std::span<uint8_t> out)>;

inline uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline uint32_t le32(const uint8_t* p) { return uint32_t(p[3]) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | p[0]; }

constexpr uint32_t kWiiMagic = 0x5D1C9EA3u, kGameCubeMagic = 0xC2339F3Du;

// The disc a file holds. `read` gives zeros for what the file leaves out (a CISO's or WBFS file's
// missing blocks, a trimmed ISO's tail) and false only when the file can't be read.
struct Container {
    std::string format;  // "ISO", "CISO" or "WBFS"
    uint64_t disc_size = 0;
    std::function<bool(uint64_t offset, std::span<uint8_t> out)> read;
};

inline std::optional<Container> open_container(FileRead file, uint64_t file_size, std::string& why) {
    uint8_t head[16] = {};
    if (file_size < sizeof head || !file(0, head)) {
        why = "the file is too short to be a disc image";
        return std::nullopt;
    }
    Container c;
    if (std::memcmp(head, "CISO", 4) == 0) {
        // "CISO", the block size (little-endian), a byte for each block (1: kept), from 8 to 0x8000.
        const uint32_t block = le32(head + 4);
        if (block < 0x800 || block > (1u << 26) || (block & (block - 1)) != 0) {
            why = "a CISO image with a block size of " + std::to_string(block) + " bytes";
            return std::nullopt;
        }
        std::vector<uint8_t> map(0x8000 - 8);
        if (file_size < 0x8000 || !file(8, map)) {
            why = "a CISO image cut short in its block map";
            return std::nullopt;
        }
        std::vector<int64_t> stored(map.size(), -1);  // block -> its place among the kept ones
        int64_t kept = 0, last = -1;
        for (size_t i = 0; i < map.size(); ++i)
            if (map[i]) stored[i] = kept++, last = int64_t(i);
        c.format = "CISO";
        c.disc_size = uint64_t(last + 1) * block;
        c.read = [file, stored = std::move(stored), block, file_size](uint64_t offset, std::span<uint8_t> out) {
            while (!out.empty()) {
                const uint64_t index = offset / block, within = offset % block;
                const size_t n = static_cast<size_t>(std::min<uint64_t>(out.size(), block - within));
                if (index >= stored.size() || stored[index] < 0) {
                    std::fill_n(out.begin(), n, uint8_t{0});
                } else {
                    const uint64_t at = 0x8000 + uint64_t(stored[index]) * block + within;
                    if (at > file_size || n > file_size - at || !file(at, out.first(n))) return false;
                }
                offset += n, out = out.subspan(n);
            }
            return true;
        };
        return c;
    }
    if (std::memcmp(head, "WBFS", 4) == 0) {
        // "WBFS", its sector count, the powers of two of its sector size (byte 8) and of its WBFS
        // sector (byte 9), a byte for each disc slot from 12. A slot's description is a disc header's
        // first 0x100 bytes, then the WBFS sector of each of the disc's (0 for none), big-endian u16s.
        const unsigned hd_shift = head[8], wbfs_shift = head[9];
        if (hd_shift < 9 || hd_shift > 16 || wbfs_shift < 15 || wbfs_shift > 30) {
            why = "a WBFS file with sector sizes this doesn't know";
            return std::nullopt;
        }
        const uint64_t hd_sector = uint64_t{1} << hd_shift;
        std::vector<uint8_t> slots(static_cast<size_t>(hd_sector - 12));
        if (!file(12, slots)) {
            why = "a WBFS file cut short in its header";
            return std::nullopt;
        }
        const auto used = std::ranges::find_if(slots, [](uint8_t b) { return b != 0; });
        if (used == slots.end()) {
            why = "a WBFS file with no disc in it";
            return std::nullopt;
        }
        const uint64_t slot = uint64_t(used - slots.begin());
        constexpr uint64_t kWiiSectors = 143432 * 2;  // a dual-layer Wii disc's 0x8000-byte sectors
        const uint64_t sectors = kWiiSectors >> (wbfs_shift - 15);
        const uint64_t info_size = (0x100 + sectors * 2 + hd_sector - 1) / hd_sector * hd_sector;
        const uint64_t info_at = hd_sector + slot * info_size;
        std::vector<uint8_t> table_bytes(static_cast<size_t>(sectors * 2));
        if (info_at + 0x100 > file_size || !file(info_at + 0x100, table_bytes)) {
            why = "a WBFS file cut short in its disc's sector table";
            return std::nullopt;
        }
        std::vector<uint16_t> table(static_cast<size_t>(sectors));
        for (size_t i = 0; i < table.size(); ++i) table[i] = uint16_t(table_bytes[2 * i] << 8 | table_bytes[2 * i + 1]);
        c.format = "WBFS";
        c.disc_size = sectors << wbfs_shift;
        c.read = [file, table = std::move(table), wbfs_shift, file_size](uint64_t offset, std::span<uint8_t> out) {
            const uint64_t size = uint64_t{1} << wbfs_shift;
            while (!out.empty()) {
                const uint64_t index = offset >> wbfs_shift, within = offset & (size - 1);
                const size_t n = static_cast<size_t>(std::min<uint64_t>(out.size(), size - within));
                if (index >= table.size() || table[index] == 0) {
                    std::fill_n(out.begin(), n, uint8_t{0});
                } else {
                    const uint64_t at = (uint64_t{table[index]} << wbfs_shift) + within;
                    if (at > file_size || n > file_size - at || !file(at, out.first(n))) return false;
                }
                offset += n, out = out.subspan(n);
            }
            return true;
        };
        return c;
    }
    c.format = "ISO";
    c.disc_size = std::max<uint64_t>(file_size, 0x8000);
    c.read = [file, file_size](uint64_t offset, std::span<uint8_t> out) {
        const uint64_t have = offset < file_size ? std::min<uint64_t>(out.size(), file_size - offset) : 0;
        if (have && !file(offset, out.first(static_cast<size_t>(have)))) return false;
        std::fill(out.begin() + static_cast<std::ptrdiff_t>(have), out.end(), uint8_t{0});
        return true;
    };
    return c;
}

// A Wii disc's game partition, kept as the disc's header says: encrypted (a retail disc), with its
// hashes but not encrypted (byte 0x61 set), or plain, with neither (bytes 0x60 and 0x61).
struct Partition {
    uint64_t offset = 0;       // its header, on the disc
    uint64_t data_offset = 0;  // its data, on the disc
    uint64_t data_size = 0;    // as stored (with the hashes, where there are any)
    bool hashed = true;
    // What it holds: 0x7C00 bytes of each 0x8000-byte block where there are hashes.
    uint64_t size() const { return hashed ? data_size / 0x8000 * 0x7C00 : data_size; }
};

enum class Encryption { none, encrypted, not_wii };

inline Encryption wii_encryption(std::span<const uint8_t> header) {
    if (header.size() < 0x62 || be32(header.data() + 0x18) != kWiiMagic) return Encryption::not_wii;
    return header[0x61] != 0 || header[0x60] != 0 ? Encryption::none : Encryption::encrypted;
}

// The game (data, type 0) partition of an unencrypted Wii disc, from the partition table at 0x40000.
inline std::optional<Partition> game_partition(const Container& c, std::string& why) {
    uint8_t header[0x62] = {};
    uint8_t groups[32] = {};
    if (!c.read(0, header) || !c.read(0x40000, groups)) {
        why = "its partition table can't be read";
        return std::nullopt;
    }
    for (int g = 0; g < 4; ++g) {
        const uint32_t count = be32(groups + 8 * g);
        const uint64_t table = uint64_t{be32(groups + 8 * g + 4)} << 2;
        if (count > 64) continue;
        std::vector<uint8_t> entries(size_t{count} * 8);
        if (count && !c.read(table, entries)) continue;
        for (uint32_t i = 0; i < count; ++i) {
            if (be32(entries.data() + 8 * i + 4) != 0) continue;  // (type 0: the game's)
            Partition p;
            p.offset = uint64_t{be32(entries.data() + 8 * i)} << 2;
            uint8_t at[8];
            if (!c.read(p.offset + 0x2B8, at)) continue;
            p.data_offset = p.offset + (uint64_t{be32(at)} << 2);
            p.data_size = uint64_t{be32(at + 4)} << 2;
            p.hashed = header[0x60] == 0;
            if (p.data_size == 0 || p.data_offset + p.data_size > c.disc_size + 0x8000) continue;
            return p;
        }
    }
    why = "it has no game partition";
    return std::nullopt;
}

// Bytes of an unencrypted partition's data, as its offsets count them.
inline bool read_partition(const Container& c, const Partition& p, uint64_t offset, std::span<uint8_t> out) {
    if (offset > p.size() || out.size() > p.size() - offset) return false;
    if (!p.hashed) return c.read(p.data_offset + offset, out);
    while (!out.empty()) {
        const uint64_t block = offset / 0x7C00, within = offset % 0x7C00;
        const size_t n = static_cast<size_t>(std::min<uint64_t>(out.size(), 0x7C00 - within));
        if (!c.read(p.data_offset + block * 0x8000 + 0x400 + within, out.first(n))) return false;
        offset += n, out = out.subspan(n);
    }
    return true;
}

}  // namespace qilin::raw_disc
