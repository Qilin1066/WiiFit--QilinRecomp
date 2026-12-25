// `qilin extract` (extract.hpp). Developer tool code: std::format is fine here.
#include "extract.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

#include "compressed_disc.hpp"
#include "raw_disc.hpp"

namespace qilin {

namespace fs = std::filesystem;

namespace {

using compressed::Result;

constexpr uint32_t kBootSize = 0x440, kBi2Offset = 0x440, kBi2Size = 0x2000, kApploaderOffset = 0x2440;
constexpr uint32_t kDolHeaderSize = 0x100;
constexpr uint32_t kMaxSystemFile = 64u << 20;  // more than any apploader, DOL or FST the console can load
constexpr size_t kPiece = 4u << 20;             // what a file is copied in

uint32_t be32(const uint8_t* p) { return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | uint32_t{p[3]}; }

std::string shown(const fs::path& p) {
    const std::u8string text = p.u8string();
    return {text.begin(), text.end()};
}

std::unexpected<std::string> fail(std::string message) { return std::unexpected(std::move(message)); }

// std::fopen through the UTF-16 name on Windows (a narrow name is read in the
// ANSI code page there), and 64-bit seeks: the tool's own, so the file is the
// same in every project whatever its runtime offers.
std::FILE* open_file(const fs::path& path, const char* mode) {
#if defined(_WIN32)
    const std::wstring wide_mode(mode, mode + std::strlen(mode));
    return _wfopen(path.c_str(), wide_mode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}
bool seek_file(std::FILE* file, int64_t offset, int whence) {
#if defined(_WIN32)
    return _fseeki64(file, offset, whence) == 0;
#else
    return fseeko(file, static_cast<off_t>(offset), whence) == 0;
#endif
}
int64_t tell_file(std::FILE* file) {
#if defined(_WIN32)
    return _ftelli64(file);
#else
    return static_cast<int64_t>(ftello(file));
#endif
}


// A file's written bytes on the disk itself (fflush, then fsync or _commit): an extraction said done
// and then a power cut, or a phone's storage pulled, left files of the right size full of nothing.
bool flush_to_disk(std::FILE* f) {
    if (std::fflush(f) != 0) return false;
#if defined(_WIN32)
    return _commit(_fileno(f)) == 0;
#else
    return fsync(fileno(f)) == 0;
#endif
}

// The image file, read at any offset from any thread: positional reads (pread, or ReadFile at an
// offset), so the workers' reads go to the drive side by side. One lock around a seek and a read
// had them wait on one another, the drive given one request at a time.
class ImageFile {
public:
    explicit ImageFile(const fs::path& path) : file_(open_file(path, "rb")) {
        if (file_ && seek_file(file_, 0, SEEK_END)) {
            const int64_t end = tell_file(file_);
            size_ = end > 0 ? static_cast<uint64_t>(end) : 0;
        }
    }
    ~ImageFile() {
        if (file_) std::fclose(file_);
    }
    ImageFile(const ImageFile&) = delete;
    ImageFile& operator=(const ImageFile&) = delete;
    bool is_open() const { return file_ != nullptr; }
    uint64_t size() const { return size_; }
    bool read(uint64_t offset, std::span<uint8_t> out) {
        if (offset > size_ || out.size() > size_ - offset) return false;
#if defined(_WIN32)
        const HANDLE h = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file_)));
        if (h == INVALID_HANDLE_VALUE) return false;
        for (size_t done = 0; done < out.size();) {
            const uint64_t at = offset + done;
            OVERLAPPED where{};
            where.Offset = static_cast<DWORD>(at);
            where.OffsetHigh = static_cast<DWORD>(at >> 32);
            const DWORD want = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1u << 30));
            DWORD got = 0;
            if (!ReadFile(h, out.data() + done, want, &got, &where) || got == 0) return false;
            done += got;
        }
        return true;
#else
        const int fd = fileno(file_);
        for (size_t done = 0; done < out.size();) {
            const ssize_t got = pread(fd, out.data() + done, out.size() - done, static_cast<off_t>(offset + done));
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
            done += static_cast<size_t>(got);
        }
        return true;
#endif
    }

private:
    std::FILE* file_ = nullptr;
    uint64_t size_ = 0;
};

// Whether an FST name can be a file's name on every host: printable (ASCII, or Windows-1252's letters
// above it), none of / \ : * ? " < > |, no trailing space or full stop, no device name.
bool host_safe(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.back() == ' ' || name.back() == '.') return false;
    if (std::ranges::any_of(name, [](char c) {
            const auto b = static_cast<unsigned char>(c);
            return b < 0x20 || b == 0x7F || std::string_view("/\\:*?\"<>|").contains(c);
        }))
        return false;
    std::string stem(name.substr(0, name.find('.')));
    for (char& c : stem)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    while (!stem.empty() && stem.back() == ' ') stem.pop_back();
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$") return false;
    return !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem.back() >= '0' && stem.back() <= '9');
}

// An FST name as the file's name: the disc's bytes are Windows-1252, written as Unicode as Dolphin
// writes them (the runtime looks for them so: fit/src/dvd.cpp's host_name). A name outside ASCII was
// refused, and the launcher then called a good image damaged.
fs::path host_name(std::string_view name) {
    if (std::ranges::all_of(name, [](char c) { return static_cast<unsigned char>(c) < 0x80; })) return fs::path(std::string(name));
    static constexpr char16_t kHigh[32] = {u'\u20AC', 0x81, u'\u201A', u'\u0192', u'\u201E', u'\u2026', u'\u2020', u'\u2021',
                                           u'\u02C6', u'\u2030', u'\u0160', u'\u2039', u'\u0152', 0x8D, u'\u017D', 0x8F,
                                           0x90, u'\u2018', u'\u2019', u'\u201C', u'\u201D', u'\u2022', u'\u2013', u'\u2014',
                                           u'\u02DC', u'\u2122', u'\u0161', u'\u203A', u'\u0153', 0x9D, u'\u017E', u'\u0178'};
    std::u16string wide;
    for (const char ch : name) {
        const auto b = static_cast<unsigned char>(ch);
        wide += b >= 0x80 && b < 0xA0 ? kHigh[b - 0x80] : static_cast<char16_t>(b);
    }
    return fs::path(wide);
}
constexpr std::string_view kNeedsDolphin = "needs Dolphin: ";

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

struct Item {
    bool directory = false;
    fs::path path;          // relative to files/
    uint64_t offset = 0, size = 0;  // a file's, in the volume
};

// The FST: its entries as paths, files' offsets as bytes (a Wii disc stores them >> 2).
Result<std::vector<Item>> parse_fst(std::span<const uint8_t> fst, unsigned shift, uint64_t volume_size, bool japanese) {
    if (fst.size() < 12 || fst[0] != 1) return fail("its file system table is malformed (no root directory)");
    const uint32_t count = be32(fst.data() + 8);
    if (count == 0 || uint64_t{count} * 12 > fst.size()) return fail("its file system table is malformed (" + std::to_string(count) + " entries)");
    const std::span<const uint8_t> names = fst.subspan(size_t{count} * 12);
    // A real disc's paths come to a few hundred kilobytes: a damaged table whose entries share one long
    // name would have them take gigabytes.
    constexpr size_t kMaxPathBytes = 4096, kMaxPathsBytes = 64u << 20;
    size_t paths = 0;
    std::vector<Item> items;
    std::vector<std::pair<uint32_t, fs::path>> open{{count, fs::path()}};  // directories being walked: their end, their path
    std::vector<std::set<std::string>> seen(1);
    for (uint32_t i = 1; i < count; ++i) {
        while (open.size() > 1 && open.back().first <= i) {
            open.pop_back();
            seen.pop_back();
        }
        const uint8_t* e = fst.data() + size_t{i} * 12;
        const uint32_t name_at = be32(e) & 0xFFFFFF;
        if (e[0] > 1 || name_at >= names.size()) return fail(std::format("its file system table's entry {} is malformed", i));
        const char* text = reinterpret_cast<const char*>(names.data()) + name_at;
        const void* end = std::memchr(text, 0, names.size() - name_at);
        if (!end) return fail(std::format("its file system table's entry {} has no name", i));
        const std::string name(text, static_cast<const char*>(end));
        if (!host_safe(name)) return fail(std::format("its file system table names a file \"{}\", which can't be a file's name here", name));
        // (A Japanese disc's names are Shift-JIS, which this doesn't convert: Dolphin's tool names them.)
        if (japanese && std::ranges::any_of(name, [](char c) { return static_cast<unsigned char>(c) >= 0x80; }))
            return fail(std::string(kNeedsDolphin) + "its file names are Japanese (Shift-JIS)");
        if (!seen.back().insert(lower(name)).second)
            return fail(std::format("its file system table has two entries called \"{}\" in one folder", name));
        Item item;
        item.directory = e[0] == 1;
        item.path = open.back().second / host_name(name);
        const size_t path_bytes = item.path.native().size();
        if (path_bytes > kMaxPathBytes || (paths += path_bytes) > kMaxPathsBytes)
            return fail(std::format("its file system table's paths are too long (entry {}): it is damaged", i));
        if (item.directory) {
            const uint32_t next = be32(e + 8);
            if (next <= i || next > open.back().first || open.size() > 64)
                return fail(std::format("its file system table's directory {} is malformed", name));
            open.emplace_back(next, item.path);
            seen.emplace_back();
        } else {
            item.offset = uint64_t{be32(e + 4)} << shift;
            item.size = be32(e + 8);
            if (item.offset > volume_size || item.size > volume_size - item.offset)
                return fail(std::format("file {} lies outside the disc", shown(item.path.generic_u8string())));
        }
        items.push_back(std::move(item));
    }
    return items;
}

// A file written whole: an error names it.
Result<void> write_file(const fs::path& path, std::span<const uint8_t> bytes) {
    std::FILE* f = open_file(path, "wb");
    if (!f) return fail("can't create " + shown(path) + ": " + std::strerror(errno));
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size() && flush_to_disk(f);
    if (std::fclose(f) != 0 || !ok) return fail("can't write " + shown(path) + " (is the drive full?)");
    return {};
}

using Reader = std::function<Result<void>(uint64_t, std::span<uint8_t>)>;

Result<void> copy_out(const Reader& read, uint64_t offset, uint64_t size, const fs::path& path) {
    std::FILE* f = open_file(path, "wb");
    if (!f) return fail("can't create " + shown(path) + ": " + std::strerror(errno));
    std::vector<uint8_t> buffer(static_cast<size_t>(std::min<uint64_t>(size, kPiece)));
    for (uint64_t done = 0; done < size;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kPiece, size - done));
        const std::span<uint8_t> piece(buffer.data(), n);
        if (auto r = read(offset + done, piece); !r) {
            std::fclose(f);
            return r;
        }
        if (std::fwrite(piece.data(), 1, n, f) != n) {
            std::fclose(f);
            return fail("can't write " + shown(path) + " (is the drive full?)");
        }
        done += n;
    }
    if (!flush_to_disk(f)) {
        std::fclose(f);
        return fail("can't write " + shown(path) + " (is the drive full?)");
    }
    if (std::fclose(f) != 0) return fail("can't write " + shown(path) + " (is the drive full?)");
    return {};
}

// A system file read whole from the volume.
Result<std::vector<uint8_t>> take(const Reader& read, uint64_t offset, uint64_t size, uint64_t volume_size, std::string_view what) {
    if (size > kMaxSystemFile) return fail(std::format("its {} is {} bytes: more than the console can load", what, size));
    if (offset > volume_size || size > volume_size - offset) return fail(std::format("its {} lies outside the disc", what));
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    if (auto r = read(offset, bytes); !r) return fail(std::move(r.error()));
    return bytes;
}

// The removal of a half-written folder, whatever happens.
struct Scratch {
    fs::path path;
    bool keep = false;
    ~Scratch() {
        if (keep || path.empty()) return;
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

Extracted done(int code, std::string message) { return Extracted{code, std::move(message)}; }

}  // namespace

Extracted extract_image(const fs::path& image, const fs::path& given_out) {
    // ("D:/x/WiiFit/", as a shell's completion gives it: the folder itself, not one inside it, which
    // put the scratch folder in the target and failed its rename after all the work.)
    const fs::path out = given_out.has_filename() || !given_out.has_relative_path() ? given_out : given_out.parent_path();
    const std::string name = shown(image.filename());
    std::error_code ec;
    if (!fs::is_regular_file(image, ec)) return done(2, "Can't find the disc image " + shown(image) + ".");
    ImageFile file(image);
    if (!file.is_open()) return done(2, "Can't open " + name + ": " + std::strerror(errno) + ".");
    uint8_t start[0x100] = {};  // (to 0x61: a Wii disc's "encryption off")
    const size_t got = static_cast<size_t>(std::min<uint64_t>(file.size(), sizeof start));
    if (!file.read(0, std::span(start, got))) return done(2, "Can't read " + name + ".");
    const auto needs_dolphin = [&](std::string_view format) {
        return done(4, std::format("{} is a Wii disc as {} {} image, whose game partition is encrypted: this reads only RVZ and WIA "
                                   "images (which keep it decrypted), so Dolphin's disc tool unpacks it.",
                                   name, format == "ISO" ? "an" : "a", format));
    };

    // What is read: the game's partition of a Wii disc (offsets in its
    // header and FST stored >> 2), or a GameCube disc.
    std::optional<compressed::Image> compressed;
    Reader volume, disc;
    uint64_t volume_size = 0;
    bool wii = false;
    std::optional<compressed::Partition> partition;
    std::optional<raw_disc::Container> container;  // a plain ISO, CISO or WBFS file's disc
    std::optional<raw_disc::Partition> plain;       // its game partition, when not encrypted
    uint64_t disc_bytes = 0, partition_at = 0;
    uint8_t container_header[0x100] = {};  // (the disc's header, out of the WBFS or CISO file)
    std::string kind;
    if (const auto format = compressed::detect(std::span(start, got))) {
        kind = std::string(compressed::name(*format));
        auto opened = compressed::Image::open([&file](uint64_t offset, std::span<uint8_t> bytes) { return file.read(offset, bytes); },
                                              file.size());
        if (!opened) {
            // An image of a newer version or with a compression this doesn't read isn't damaged: Dolphin's
            // tool may read it (it was "damaged, make it again", with no fallback).
            const std::string& why = opened.error();
            if (why.contains("newer version") || why.contains("which this can't read") || why.contains("doesn't have"))
                return done(4, "Can't read " + name + ", " + (kind == "RVZ" ? "an " : "a ") + kind + " image, here: " + why +
                                   ". Dolphin's disc tool unpacks it.");
            return done(2, "Can't read " + name + ", " + (kind == "RVZ" ? "an " : "a ") + kind + " image: " + why + ".");
        }
        compressed.emplace(std::move(*opened));
        const compressed::Image& c = *compressed;
        disc = [&c](uint64_t offset, std::span<uint8_t> bytes) { return c.read_disc(offset, bytes); };
        if (c.disc_type() == compressed::DiscType::wii) {
            if (*format == compressed::Format::gcz) return needs_dolphin("GCZ");
            const auto data = c.data_partition();
            if (!data) return done(2, name + " is a Wii disc without a game partition.");
            if (!c.partitions()[*data].readable) return done(2, name + "'s game partition isn't stored in it.");
            partition = c.partitions()[*data];
            const size_t index = *data;
            volume = [&c, index](uint64_t offset, std::span<uint8_t> bytes) { return c.read_partition(index, offset, bytes); };
            volume_size = partition->size();
            partition_at = partition->offset;
            wii = true;
        } else if (c.disc_type() == compressed::DiscType::gamecube) {
            volume = disc;
            volume_size = c.disc_size();
        } else {
            return done(2, name + " isn't a Wii or GameCube disc: its header has neither's magic word.");
        }
        disc_bytes = c.disc_size();
    } else if ((got >= 4 && (std::memcmp(start, "WBFS", 4) == 0 || std::memcmp(start, "CISO", 4) == 0)) ||
               (got >= 0x20 && be32(start + 0x18) == compressed::kWiiMagic)) {
        // A WBFS or CISO file (a block map over the disc), or a Wii ISO: a GameCube disc in one, and a Wii
        // disc whose partitions aren't encrypted (a development or homebrew disc), are read here; a
        // retail Wii disc's encrypted partition goes to the fallback. (Every WBFS and CISO file went there.)
        std::string why;
        container = raw_disc::open_container([&file](uint64_t offset, std::span<uint8_t> bytes) { return file.read(offset, bytes); },
                                             file.size(), why);
        // (One this can't make out, an unusual tool's layout, still goes to the fallback, which may.)
        if (!container) return needs_dolphin(std::memcmp(start, "WBFS", 4) == 0 ? "WBFS" : std::memcmp(start, "CISO", 4) == 0 ? "CISO" : "ISO");
        kind = container->format;
        uint8_t* header = container_header;
        if (!container->read(0, std::span(container_header))) return needs_dolphin(kind);
        const raw_disc::Container& rc = *container;
        disc = [&rc](uint64_t offset, std::span<uint8_t> bytes) -> Result<void> {
            if (!rc.read(offset, bytes)) return fail("can't read " + std::to_string(bytes.size()) + " bytes at offset " + std::to_string(offset));
            return {};
        };
        disc_bytes = rc.disc_size;
        switch (raw_disc::wii_encryption(std::span<const uint8_t>(header, 0x100))) {
        case raw_disc::Encryption::encrypted: return needs_dolphin(kind);
        case raw_disc::Encryption::none: {
            plain = raw_disc::game_partition(rc, why);
            if (!plain) return done(2, name + " is a Wii disc whose partitions aren't encrypted, but " + why + ".");
            const raw_disc::Partition& pp = *plain;
            volume = [&rc, &pp](uint64_t offset, std::span<uint8_t> bytes) -> Result<void> {
                if (!raw_disc::read_partition(rc, pp, offset, bytes))
                    return fail("can't read " + std::to_string(bytes.size()) + " bytes at offset " + std::to_string(offset) + " of its game partition");
                return {};
            };
            volume_size = pp.size();
            partition_at = pp.offset;
            wii = true;
            kind += ", not encrypted";
            break;
        }
        case raw_disc::Encryption::not_wii:
            if (be32(header + 0x1C) != compressed::kGameCubeMagic) return done(2, name + " isn't a Wii or GameCube disc: its header has neither's magic word.");
            volume = disc;
            volume_size = std::max<uint64_t>(rc.disc_size, 1'459'978'240);
            break;
        }
    } else if (got >= 0x20 && be32(start + 0x1C) == compressed::kGameCubeMagic) {
        kind = "ISO";
        disc = [&file](uint64_t offset, std::span<uint8_t> bytes) -> Result<void> {
            // A trimmed image's missing tail reads as zero.
            const uint64_t have = offset < file.size() ? std::min<uint64_t>(bytes.size(), file.size() - offset) : 0;
            if (have && !file.read(offset, bytes.first(static_cast<size_t>(have))))
                return fail("can't read " + std::to_string(have) + " bytes at offset " + std::to_string(offset));
            std::fill(bytes.begin() + static_cast<std::ptrdiff_t>(have), bytes.end(), uint8_t{0});
            return {};
        };
        volume = disc;
        if (file.size() > (uint64_t{16} << 30)) return done(2, name + " is larger than any disc: it isn't a disc image this reads.");
        volume_size = std::max<uint64_t>(file.size(), 1'459'978'240);
    } else {
        return done(2, name + " isn't a disc image this reads (RVZ, WIA, GCZ, WBFS, CISO or ISO).");
    }
    const unsigned shift = wii ? 2 : 0;
    const auto unreadable = [&](const std::string& why) {
        return done(2, "Can't extract " + name + " (" + kind + "): " + why + ".");
    };

    // Everything but the files' contents, read and checked before anything is written.
    auto boot = take(volume, 0, kBootSize, volume_size, "boot.bin");
    if (!boot) return unreadable(boot.error());
    auto bi2 = take(volume, kBi2Offset, kBi2Size, volume_size, "bi2.bin");
    if (!bi2) return unreadable(bi2.error());
    auto apploader_head = take(volume, kApploaderOffset, 0x20, volume_size, "apploader");
    if (!apploader_head) return unreadable(apploader_head.error());
    const uint64_t apploader_size = 0x20 + uint64_t{be32(apploader_head->data() + 0x14)} + be32(apploader_head->data() + 0x18);
    auto apploader = take(volume, kApploaderOffset, apploader_size, volume_size, "apploader");
    if (!apploader) return unreadable(apploader.error());
    const uint64_t dol_offset = uint64_t{be32(boot->data() + 0x420)} << shift;
    auto dol_head = take(volume, dol_offset, kDolHeaderSize, volume_size, "main.dol");
    if (!dol_head) return unreadable(dol_head.error());
    uint64_t dol_size = 0;
    for (unsigned slot = 0; slot < 18; ++slot) {
        const uint32_t length = be32(dol_head->data() + 0x90 + 4 * slot);
        if (length) dol_size = std::max(dol_size, uint64_t{be32(dol_head->data() + 4 * slot)} + length);
    }
    if (dol_size <= kDolHeaderSize) return unreadable("its main.dol has no sections");
    auto dol = take(volume, dol_offset, dol_size, volume_size, "main.dol");
    if (!dol) return unreadable(dol.error());
    auto fst = take(volume, uint64_t{be32(boot->data() + 0x424)} << shift, uint64_t{be32(boot->data() + 0x428)} << shift, volume_size,
                    "file system table");
    if (!fst) return unreadable(fst.error());
    auto items = parse_fst(*fst, shift, volume_size, (*boot)[3] == 'J');
    if (!items) {
        if (items.error().starts_with(kNeedsDolphin))
            return done(4, "Can't extract " + name + " here: " + items.error().substr(kNeedsDolphin.size()) + ". Dolphin's disc tool unpacks it.");
        return unreadable(items.error());
    }
    // A GameCube ISO is trimmed only after its last file: one whose files run past its end was cut short
    // (a download or copy interrupted), and their missing bytes were extracted as zeros without a word.
    if (!compressed && kind == "ISO")
        for (const Item& item : *items)
            if (!item.directory && item.offset + item.size > file.size())
                return unreadable(std::format("the image is cut short ({} bytes; files/{} ends at {}): copy or download it again",
                                              file.size(), shown(item.path.generic_u8string()), item.offset + item.size));
    // A Wii disc's own header and its game partition's header: plain on the disc.
    struct Extra {
        const char* path;
        uint64_t offset, size;
    };
    std::vector<Extra> extras;
    if (wii) {
        auto head = take(disc, partition_at, 0x2C0, disc_bytes, "partition header");
        if (!head) return unreadable(head.error());
        const uint8_t* h = head->data();
        const uint64_t p = partition_at;
        extras = {{"disc/header.bin", 0, 0x100},
                  {"disc/region.bin", 0x4E000, 0x20},
                  {"ticket.bin", p, 0x2A4},
                  {"tmd.bin", p + (uint64_t{be32(h + 0x2A8)} << 2), be32(h + 0x2A4)},
                  {"cert.bin", p + (uint64_t{be32(h + 0x2B0)} << 2), be32(h + 0x2AC)},
                  {"h3.bin", p + (uint64_t{be32(h + 0x2B4)} << 2), 0x18000}};
    }
    std::vector<std::pair<const Extra*, std::vector<uint8_t>>> extra_bytes;
    for (const Extra& e : extras) {
        auto bytes = take(disc, e.offset, e.size, disc_bytes, e.path);
        if (!bytes) return unreadable(bytes.error());
        extra_bytes.emplace_back(&e, std::move(*bytes));
    }

    // The folder: written beside `out`, then renamed.
    if (fs::exists(out, ec)) {
        if (!fs::is_directory(out, ec)) return done(2, "Can't extract into " + shown(out) + ": it is a file.");
        if (!fs::is_empty(out, ec)) return done(2, "Can't extract into " + shown(out) + ": the folder isn't empty.");
    }
    const fs::path parent = out.has_parent_path() ? out.parent_path() : fs::path(".");
    fs::create_directories(parent, ec);
    // (Built as paths, not through a UTF-8 std::string, which Windows reads in the ANSI code page.)
    fs::path scratch_leaf = u8".";
    scratch_leaf += out.filename();
    scratch_leaf += u8".partial";
    Scratch scratch{parent / scratch_leaf};
    fs::remove_all(scratch.path, ec);  // an earlier attempt's, interrupted
    const auto made = [&](const fs::path& folder) -> bool { return fs::create_directories(folder, ec) || fs::is_directory(folder, ec); };
    if (!made(scratch.path / "sys") || !made(scratch.path / "files"))
        return done(2, "Can't create a folder in " + shown(parent) + ": " + ec.message() + ".");
    const auto write_failed = [&](const std::string& why) { return done(2, "Can't extract " + name + ": " + why + "."); };
    const std::pair<const char*, const std::vector<uint8_t>*> system[] = {
        {"boot.bin", &*boot}, {"bi2.bin", &*bi2}, {"apploader.img", &*apploader}, {"main.dol", &*dol}, {"fst.bin", &*fst}};
    for (const auto& [leaf, bytes] : system)
        if (auto r = write_file(scratch.path / "sys" / leaf, *bytes); !r) return write_failed(r.error());
    for (const auto& [e, bytes] : extra_bytes) {
        const fs::path path = scratch.path / fs::path(e->path).make_preferred();  // (a \\?\ path takes no '/')
        if (!made(path.parent_path())) return done(2, "Can't create a folder in " + shown(scratch.path) + ": " + ec.message() + ".");
        if (auto r = write_file(path, bytes); !r) return write_failed(r.error());
    }
    std::vector<const Item*> files;
    uint64_t file_bytes = 0;
    for (const Item& item : *items) {
        if (item.directory) {
            if (!made(scratch.path / "files" / item.path))
                return done(2, "Can't create a folder in " + shown(scratch.path) + ": " + ec.message() + ".");
        } else {
            files.push_back(&item);
            file_bytes += item.size;
        }
    }
    std::ranges::sort(files, {}, &Item::offset);

    // The files, a few at a time (each decompresses its own chunks).
    std::atomic<size_t> next{0};
    std::mutex error_mutex;
    std::string error;
    const auto worker = [&] {
        for (size_t k = next++; k < files.size(); k = next++) {
            {
                const std::lock_guard lock(error_mutex);
                if (!error.empty()) return;
            }
            if (auto r = copy_out(volume, files[k]->offset, files[k]->size, scratch.path / "files" / files[k]->path); !r) {
                const std::lock_guard lock(error_mutex);
                if (error.empty()) error = "files/" + shown(files[k]->path.generic_u8string()) + ": " + r.error();
                return;
            }
        }
    };
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 8u);
    std::vector<std::thread> pool;
    try {
        for (unsigned t = 1; t < threads; ++t) pool.emplace_back(worker);
    } catch (const std::system_error&) {  // no thread to be had: fewer do as well
    }
    worker();
    for (std::thread& t : pool) t.join();
    if (!error.empty()) return write_failed(error);

    if (fs::exists(out, ec)) fs::remove(out, ec);  // (an empty folder, checked above)
    fs::rename(scratch.path, out, ec);
    if (ec) return done(2, "Can't move the extracted disc into " + shown(out) + ": " + ec.message() + ".");
    scratch.keep = true;
    const char* id_end = reinterpret_cast<const char*>(compressed ? compressed->header().data() : container ? container_header : start);
    return done(0, std::format("Extracted {} ({}, disc {} revision {}): {} files, {} bytes, into {}.", name, kind,
                               std::string_view(id_end, 6), static_cast<unsigned>(static_cast<uint8_t>(id_end[7])), files.size(),
                               file_bytes, shown(out)));
}

}  // namespace qilin
