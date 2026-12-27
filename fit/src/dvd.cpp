// The DVD library's replacements: the disc's file system from sys/fst.bin,
// file data from the extracted files/ folder.
//
// Guest structures (RVL SDK, dvd.h): a DVDCommandBlock is 0x30 bytes, with its
// state at +0x0C (0 done, 1 busy) and the bytes transferred at +0x20; a
// DVDFileInfo is a command block, then the file's start (in 4-byte units, as
// the Wii's FST stores it) at +0x30, its length at +0x34 and the callback for
// asynchronous reads at +0x38.
#include <cstdlib>
#include <set>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <system_error>
#include <thread>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "board.hpp"
#include "boot.hpp"
#include "input.hpp"
#include "qilin/disc_assets.hpp"
#include "qilin/path.hpp"
#include "qilin/rt/file.hpp"
#include "os.hpp"
#include "sdk.hpp"
#include "threads.hpp"
#include "priority.hpp"
#include "qilin/rt/thread.hpp"
#include "video.hpp"

namespace fit {
namespace rt = qilin::rt;
using rt::Cpu;

namespace {

struct Entry {
    bool dir;
    std::string name;
    uint32_t parent;  // dirs: the parent's index; files: the containing dir
    uint32_t start;   // files: offset on the disc / 4; dirs: unused
    uint32_t size;    // files: length; dirs: index after the last entry inside
    std::string path; // relative to files/, with '/'
    std::filesystem::path host;  // path as an extractor names it, under game_folder()/files
};

// An FST name as the file an extractor made: the disc's bytes are Windows-1252 (Shift-JIS on a
// Japanese disc), and Dolphin writes them as Unicode names. The name was given to the host as
// bytes: on Windows (the process's code page UTF-8, by the game's manifest) a byte such as 0xE9
// is no UTF-8 and the path couldn't be made at all, and elsewhere it was looked for as bytes no
// extractor writes, so the file "isn't there". ASCII names, as all of the American disc's, are
// unchanged.
std::filesystem::path host_name(const std::string& name) {
    if (std::all_of(name.begin(), name.end(), [](char ch) { return static_cast<unsigned char>(ch) < 0x80; })) return name;
#if defined(_WIN32)
    if (game().id && game().id[3] == 'J') {
        const int n = MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0);
        std::wstring wide(static_cast<size_t>(n > 0 ? n : 0), L'\0');
        if (n > 0 && MultiByteToWideChar(932, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), wide.data(), n) == n) return wide;
    }
#endif
    // Windows-1252's 0x80 to 0x9F (the five it leaves out kept as their Latin-1 controls), Latin-1 above.
    static constexpr char16_t kHigh[32] = {u'\u20AC', 0x81, u'\u201A', u'\u0192', u'\u201E', u'\u2026', u'\u2020', u'\u2021',
                                           u'\u02C6', u'\u2030', u'\u0160', u'\u2039', u'\u0152', 0x8D, u'\u017D', 0x8F,
                                           0x90, u'\u2018', u'\u2019', u'\u201C', u'\u201D', u'\u2022', u'\u2013', u'\u2014',
                                           u'\u02DC', u'\u2122', u'\u0161', u'\u203A', u'\u0153', 0x9D, u'\u017E', u'\u0178'};
    std::u16string wide;
    for (const char ch : name) {
        const auto b = static_cast<unsigned char>(ch);
        wide += b >= 0x80 && b < 0xA0 ? kHigh[b - 0x80] : static_cast<char16_t>(b);
    }
    return std::filesystem::path(wide);
}

std::filesystem::path g_fst_folder, g_files_folder;
std::vector<Entry> g_fst;
std::map<uint32_t, uint32_t> g_by_start;  // a file's start -> its entry
uint32_t g_current_dir = 0;
bool g_auto_invalidation = true;

uint32_t be32(const std::vector<uint8_t>& d, size_t at) {
    return uint32_t{d[at]} << 24 | uint32_t{d[at + 1]} << 16 | uint32_t{d[at + 2]} << 8 | d[at + 3];
}

// Disc names become host path components. Reject names interpreted as paths or devices.
bool fst_host_name(std::string_view name) {
    if (name.empty() || name == "." || name == ".." || name.back() == '.' || name.back() == ' ') return false;
    for (unsigned char c : name)
        if (c < 0x20 || c == 0x7f || std::string_view("/\\:*?\"<>|").find(char(c)) != std::string_view::npos) return false;
    std::string stem(name.substr(0, name.find('.')));
    for (char& c : stem) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" || stem == "CONOUT$") return false;
    return !(stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' && stem[3] <= '9');
}

std::vector<uint8_t> g_fst_image;  // sys/fst.bin as read, for the copy in guest memory (place_fst)

constexpr uintmax_t kMaxFstSize = (24ull + 64ull) << 20;  // Wii MEM1 and MEM2 combined.

void load_fst() {
    if (!g_fst.empty()) return;
    const auto path = game_folder() / "sys" / "fst.bin";
    std::error_code size_error;
    const uintmax_t size = std::filesystem::file_size(path, size_error);
    if (!size_error && size > kMaxFstSize)
        rt::fatal(nullptr, "the disc's file table %s is larger than Wii memory", qilin::utf8_path(path).c_str());
    std::vector<uint8_t> d;
    if (FILE* f = rt::open_file(path, "rb")) {
        uint8_t buf[65536];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) {
            if (n > kMaxFstSize - d.size()) {
                std::fclose(f);
                rt::fatal(nullptr, "the disc's file table %s is larger than Wii memory", qilin::utf8_path(path).c_str());
            }
            d.insert(d.end(), buf, buf + n);
        }
        const bool complete = std::feof(f) != 0 && std::ferror(f) == 0;
        std::fclose(f);
        if (!complete) rt::fatal(nullptr, "cannot finish reading the disc's file table %s: extract the disc again", qilin::utf8_path(path).c_str());
    }
    if (d.size() < 12) rt::fatal(nullptr, "cannot read the disc's file table %s (missing, or cut short): extract the disc again", qilin::utf8_path(path).c_str());
    g_fst_image = d;
    if (d[0] != 1 || be32(d, 4) != 0) rt::fatal(nullptr, "%s has an invalid root directory: the disc's copy is damaged, extract the disc again", qilin::utf8_path(path).c_str());
    const uint32_t count = be32(d, 8);
    const size_t strings = size_t{count} * 12;
    if (count == 0 || strings > d.size()) rt::fatal(nullptr, "%s is malformed: the disc's copy is damaged, extract the disc again", qilin::utf8_path(path).c_str());
    g_fst.resize(count);
    // Directories own the entries up to their end index; walk with a stack of them.
    std::vector<uint32_t> dirs{0};
    g_fst[0] = {true, "", 0, 0, count, "", {}};
    for (uint32_t i = 1; i < count; ++i) {
        while (dirs.size() > 1 && i >= g_fst[dirs.back()].size) dirs.pop_back();
        const size_t e = size_t{i} * 12;
        const uint32_t name_at = be32(d, e) & 0xFFFFFFu;
        if (d[e] > 1) rt::fatal(nullptr, "%s: entry %u has an unknown type", qilin::utf8_path(path).c_str(), i);
        if (name_at >= d.size() - strings) rt::fatal(nullptr, "%s: entry %u has a name outside the table", qilin::utf8_path(path).c_str(), i);
        const auto first = d.begin() + static_cast<std::ptrdiff_t>(strings + name_at);
        const auto end = std::find(first, d.end(), uint8_t{0});
        if (end == d.end() || end == first) rt::fatal(nullptr, "%s: entry %u has an empty or unterminated name", qilin::utf8_path(path).c_str(), i);
        std::string name(first, end);
        if (!fst_host_name(name)) rt::fatal(nullptr, "%s: entry %u has an unsafe host file name", qilin::utf8_path(path).c_str(), i);
        Entry& x = g_fst[i];
        x.dir = d[e] != 0;
        x.name = name;
        x.parent = dirs.back();
        x.start = be32(d, e + 4);
        x.size = be32(d, e + 8);
        x.path = g_fst[x.parent].path.empty() ? name : g_fst[x.parent].path + "/" + name;
        x.host = g_fst[x.parent].host / host_name(name);
        if (x.dir) {
            if (be32(d, e + 4) != x.parent || x.size <= i || x.size > g_fst[x.parent].size || dirs.size() >= 128)
                rt::fatal(nullptr, "%s: entry %u has an invalid directory hierarchy", qilin::utf8_path(path).c_str(), i);
            dirs.push_back(i);
        } else {
            // Empty entries and aliases can share an offset with a longer file.
            const auto [entry, added] = g_by_start.try_emplace(x.start, i);
            if (!added && g_fst[entry->second].size <= x.size) entry->second = i;
        }
    }
    g_fst_folder = game_folder();
    g_files_folder = qilin::disc_assets(g_fst_folder);
}

std::filesystem::path disc_file(const std::filesystem::path& child) {
    const auto& folder = game_folder();
    if (folder.native() == g_fst_folder.native()) return g_files_folder / child;
    return qilin::disc_assets(folder) / child;
}

bool same_name(const std::string& a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// The SDK's lookup: from the current directory, or the root after a leading
// '/'; "." and ".." step in place and up; names compare without case.
int32_t path_to_entry(std::string_view path) {
    uint32_t dir = g_current_dir;
    if (!path.empty() && path[0] == '/') {
        dir = 0;
        path.remove_prefix(1);
    }
    while (!path.empty()) {
        const size_t slash = path.find('/');
        const std::string_view part = path.substr(0, slash);
        path = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            dir = g_fst[dir].parent;
            continue;
        }
        bool found = false;
        const bool as_dir = slash != std::string_view::npos;  // (a '/' after the name: only a directory, as the SDK looks)
        for (uint32_t i = dir + 1; i < g_fst[dir].size;) {
            if (same_name(g_fst[i].name, part) && (g_fst[i].dir || !as_dir)) {
                if (!g_fst[i].dir && !path.empty()) return -1;  // a file used as a directory
                dir = i;
                found = true;
                break;
            }
            i = g_fst[i].dir ? g_fst[i].size : i + 1;
        }
        if (!found) return -1;
    }
    return static_cast<int32_t>(dir);
}

// Whether an environment switch is on ("1", not "0" or empty).
bool env_on(const char* name, bool otherwise) {
    const char* v = std::getenv(name);
    return v && *v ? *v != '0' : otherwise;
}

// A disc file opened for reading, read at a place given each time (pread), never through a stream: a
// file replaced while it is kept open is not half read from a stream's buffer, and two threads may read
// the same one. On Windows shared for writing, deletion and renaming as well: a file kept open between
// reads (OpenFiles) doesn't stop a launcher re-extracting the disc folder, or a backup program, from
// replacing it.
class DiscFile {
public:
    explicit DiscFile(const std::filesystem::path& path) {
        if (!rt::valid_file_path(path)) return;
#if defined(_WIN32)
        h_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (h_ == INVALID_HANDLE_VALUE) h_ = nullptr;
#else
        do fd_ = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        while (fd_ < 0 && errno == EINTR);
#endif
    }
    ~DiscFile() {
#if defined(_WIN32)
        if (h_) CloseHandle(h_);
#else
        if (fd_ >= 0) ::close(fd_);
#endif
    }
    DiscFile(const DiscFile&) = delete;
    DiscFile& operator=(const DiscFile&) = delete;
    bool is_open() const {
#if defined(_WIN32)
        return h_ != nullptr;
#else
        return fd_ >= 0;
#endif
    }
    // `bytes` at `offset` into `out` (guest memory); how many were read (fewer: the file ends, or an error).
    size_t read_to_guest(uint64_t offset, uint8_t* out, size_t bytes) {
        constexpr size_t kChunk = size_t(1) << 20;
        thread_local std::unique_ptr<uint8_t[]> buffer;
        if (!buffer) buffer.reset(new uint8_t[kChunk]);
        size_t done = 0;
        while (done < bytes) {
            const size_t want = std::min(kChunk, bytes - done);
            size_t got = 0;
#if defined(_WIN32)
            OVERLAPPED at{};
            at.Offset = static_cast<DWORD>(offset + done), at.OffsetHigh = static_cast<DWORD>((offset + done) >> 32);
            DWORD n = 0;
            if (!ReadFile(h_, buffer.get(), static_cast<DWORD>(want), &n, &at) && GetLastError() != ERROR_HANDLE_EOF) return done;
            got = n;
#else
            ssize_t n;
            do n = ::pread(fd_, buffer.get(), want, static_cast<off_t>(offset + done));
            while (n < 0 && errno == EINTR);
            if (n < 0) return done;
            got = static_cast<size_t>(n);
#endif
            std::memcpy(out + done, buffer.get(), got);
            done += got;
            if (got < want) break;
        }
        return done;
    }

private:
#if defined(_WIN32)
    HANDLE h_ = nullptr;
#else
    int fd_ = -1;
#endif
};

// The disc's files kept open between reads. Each read opened its file and closed it again: a
// scene's loads read a few archives in many pieces, and a sound stream reads one file a block at a
// time all through it, so nearly every open was of the file the read before had just closed, each
// going through the path lookup and the virus scanner's look at an opened file again (a fraction of
// a millisecond to tens of milliseconds a time). Now the kMost used last stay open, the least
// recently read closed first, and all of them once the drive has been idle for kIdle, so between
// scenes nothing is held. A read that fails drops its file, so the retry opens it afresh. Shared by
// the reader thread and the reads made in place on the game's thread, under a lock; a file in use
// stays open until its read is over.
// FIT_DVD_KEEP_OPEN=0: each read opens and closes its file, as before (for comparing).
class OpenFiles {
public:
    static constexpr size_t kMost = 8;
    static constexpr auto kIdle = std::chrono::seconds(2);
    // The file at `path`, kept from a read before or opened now (`opened`; its time in `open_ns`).
    // Opened without the lock: a sleeping drive's open holds nobody else.
    std::shared_ptr<DiscFile> get(const std::filesystem::path& path, bool& opened, uint64_t& open_ns) {
        const auto now = std::chrono::steady_clock::now();
        opened = false;
        open_ns = 0;
        {
            const std::lock_guard l(lock_);
            for (Slot& s : open_)
                if (s.path == path) {
                    s.used = now;
                    return s.file;
                }
        }
        auto file = std::make_shared<DiscFile>(path);
        opened = true;
        const auto after = std::chrono::steady_clock::now();
        open_ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(after - now).count());
        if (!file->is_open()) return file;  // (not kept: the next try opens it again)
        const std::lock_guard l(lock_);
        ++opens_;
        if (path == last_closed_) ++reopens_;
        if (!keep_) {
            last_closed_ = path;
            return file;
        }
        if (open_.size() >= kMost) {
            const auto oldest = std::min_element(open_.begin(), open_.end(), [](const Slot& a, const Slot& b) { return a.used < b.used; });
            last_closed_ = oldest->path;
            open_.erase(oldest);
        }
        open_.push_back({path, file, after});
        return file;
    }
    void drop(const std::filesystem::path& path) {
        const std::lock_guard l(lock_);
        std::erase_if(open_, [&](const Slot& s) { return s.path == path; });
    }
    void close_idle() {
        const std::lock_guard l(lock_);
        const auto now = std::chrono::steady_clock::now();
        for (auto it = open_.begin(); it != open_.end();)
            if (now - it->used >= kIdle) last_closed_ = it->path, it = open_.erase(it);
            else ++it;
    }
    void close_all() {
        const std::lock_guard l(lock_);
        open_.clear();
    }
    size_t size() {
        const std::lock_guard l(lock_);
        return open_.size();
    }
    uint64_t opens() {
        const std::lock_guard l(lock_);
        return opens_;
    }
    uint64_t reopens() {  // opens of the file closed last (what keeping them open spares)
        const std::lock_guard l(lock_);
        return reopens_;
    }

private:
    struct Slot {
        std::filesystem::path path;
        std::shared_ptr<DiscFile> file;
        std::chrono::steady_clock::time_point used;
    };
    const bool keep_ = env_on("FIT_DVD_KEEP_OPEN", true);
    std::mutex lock_;
    std::vector<Slot> open_;
    std::filesystem::path last_closed_;
    uint64_t opens_ = 0, reopens_ = 0;
};
// Never destroyed: the reader thread may still hold it as the process exits.
OpenFiles& g_open_files = *new OpenFiles;

// FIT_DVD_TRACE=1: each read said, with where its time went and the drive's counts so far.
bool g_dvd_trace = env_on("FIT_DVD_TRACE", false);
std::atomic<uint64_t> g_reads{0};

// What a read is for (the trace and the slow line), and what it spent.
struct ReadNote {
    uint32_t prio = 2;
    const char* kind = "the game waits";
    uint64_t open_ns = 0, read_ns = 0;
    bool opened = false;
};

// Disc bytes [at, at + count) after a file's end, into out (guest memory): the next files' bytes
// where they lie (the disc packs files 4 bytes apart, so a read rounded up to the drive's 32 bytes
// reaches into the next one), zeros between them. A file that can't be read leaves its part zero.
// Files are read into guest memory through a host buffer (DiscFile::read_to_guest), never
// straight in: the texture cache may have write-protected the pages.
void read_following(uint64_t at, uint8_t* out, uint32_t count) {
    std::memset(out, 0, count);
    auto it = g_by_start.upper_bound(static_cast<uint32_t>(at >> 2));
    if (it != g_by_start.begin()) --it;
    for (; it != g_by_start.end() && (uint64_t{it->first} << 2) < at + count; ++it) {
        const Entry& f = g_fst[it->second];
        const uint64_t lo = std::max(at, uint64_t{f.start} << 2), hi = std::min(at + count, (uint64_t{f.start} << 2) + f.size);
        if (lo >= hi) continue;
        const auto host = disc_file(f.host);
        bool opened = false;
        uint64_t open_ns = 0;
        const auto h = g_open_files.get(host, opened, open_ns);
        if (!h->is_open()) continue;
        if (h->read_to_guest(lo - (uint64_t{f.start} << 2), out + (lo - at), static_cast<size_t>(hi - lo)) == hi - lo) continue;
        std::memset(out + (lo - at), 0, static_cast<size_t>(hi - lo));
        g_open_files.drop(host);
    }
}

std::atomic<bool> g_folder_away{false};  // a read waits for the disc's folder (disc_folder_away)
bool files_folder_gone() {
    std::error_code ec;
    return !g_files_folder.empty() && !std::filesystem::is_directory(g_files_folder, ec);
}
bool file_missing(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (status.type() != std::filesystem::file_type::not_found) return false;
    if (!ec) return true;
#if defined(_WIN32)
    // MSVC's library and libc++ (llvm-mingw's, zig's) report Windows' own codes, whose generic condition
    // also labels invalid file names as missing, so only the two "not found" codes are taken. MinGW GCC's
    // libstdc++ reports the C runtime's errno instead (an invalid name is EINVAL there): its value is compared.
    if (ec.category() == std::generic_category()) return ec.value() == ENOENT || ec.value() == ENOTDIR;
    return ec == std::error_code(ERROR_FILE_NOT_FOUND, std::system_category()) ||
           ec == std::error_code(ERROR_PATH_NOT_FOUND, std::system_category());
#else
    return ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory;
#endif
}

// The file whose FST start is `start`, for a read of `length` bytes at `offset` into `addr`, checked
// on the game's thread, so that a wrong read stops there with the game's registers.
const Entry& entry_for_read(Cpu& c, uint32_t start, uint32_t& addr, uint32_t length, uint32_t offset) {
    const auto it = g_by_start.find(start);
    if (it == g_by_start.end()) rt::fatal(&c, "DVD read from %09llX, which starts no file",
                                             static_cast<unsigned long long>(uint64_t{start} << 2));  // (past 4 GB on a dual-layer Wii disc)
    const Entry& e = g_fst[it->second];
    // (The SDK lets a read run up to 31 bytes past a file's end, whatever its size: rounding the size
    // up to 32 allowed none past a file whose size was a multiple of 32, and stopped the game.)
    if (uint64_t{offset} + length > uint64_t{e.size} + 31)
        rt::fatal(&c, "DVD read past the end of %s (%u bytes at %u)", e.path.c_str(), length, offset);
    if (length == 0) return e;
    // (a read into anything but MEM1 or MEM2 ran on into the host's memory)
    const uint32_t a = addr & 0x3FFFFFFFu;  // (cached, uncached or physical)
    const auto inside = [&](uint32_t lo, uint32_t hi) { return a >= lo && a < hi && length <= hi - a; };
    if (!inside(0, 0x01800000u) && !inside(0x10000000u, 0x14000000u))
        rt::fatal(&c, "DVD read of %s into %08X (%u bytes), outside the console's memory", e.path.c_str(), addr, length);
    // Written through the cached view: the drive's DMA takes any view of the memory, but only the
    // cached ones are at rt::guest_ptr (an uncached buffer, valid on the console, faulted here).
    addr = cached_view(addr);
    return e;
}

// What the drive returns for `length` bytes of `e` at `offset`, into `out` (guest memory, or a host
// buffer the game's thread copies in later): any thread. False with `failure` said when it can't be
// read; the caller stops the game with it, on the game's thread.
bool read_bytes(const Entry& e, uint8_t* out, uint32_t length, uint32_t offset, std::string& failure, ReadNote& note) {
    if (length == 0) return true;
    const auto host = disc_file(e.host);
    const uint32_t data_size = offset < e.size ? std::min(length, e.size - offset) : 0;
    const auto read_tail = [&] {
        if (data_size < length) read_following((uint64_t{e.start} << 2) + offset + data_size, out + data_size, length - data_size);
    };
    if (data_size == 0) {
        read_tail();
        return true;
    }
    // Read only the bytes owned by this file. Sector padding comes from the
    // following disc ranges and must not depend on bytes outside this file.
    const auto read = [&](const char*& why) {
        const auto file = g_open_files.get(host, note.opened, note.open_ns);
        if (!file->is_open()) {
            why = "it can't be opened";
            return false;
        }
        const auto began = std::chrono::steady_clock::now();
        const bool complete = file->read_to_guest(offset, out, data_size) == data_size;
        note.read_ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count());
        why = "a short read";
        if (!complete) {
            g_open_files.drop(host);  // (the retry opens it afresh)
            return false;
        }
        read_tail();
        return true;
    };
    const char* why = "";
    bool ok = read(why);
    const uint64_t reads = g_reads.fetch_add(1, std::memory_order_relaxed) + 1;
    // A slow read (a drive spinning up, a file scanned as it opens) is said, with where its time
    // went; every read with FIT_DVD_TRACE=1, with the drive's counts so far.
    if (ok && (g_dvd_trace || note.open_ns + note.read_ns >= 100'000'000u))
        rt::log("DVD: %u bytes at %u of %s (priority %u, %s): %.2f ms opening the file%s, %.2f ms reading; %llu reads, %llu files opened "
                "(%llu the file closed last)",
                length, offset, e.path.c_str(), note.prio, note.kind, double(note.open_ns) / 1e6, note.opened ? "" : " (kept open)",
                double(note.read_ns) / 1e6, static_cast<unsigned long long>(reads), static_cast<unsigned long long>(g_open_files.opens()),
                static_cast<unsigned long long>(g_open_files.reopens()));
    // The whole folder gone (a USB drive pulled, a network share away): the game waits for it, as the
    // console waits for its disc, however long that is; the window goes on and says so (disc_folder_away).
    const auto wait_for_folder = [&] {
        while (!ok && files_folder_gone()) {
            if (!g_folder_away.exchange(true)) rt::log("DVD: %s can't be reached: the game waits for it", qilin::utf8_path(g_files_folder).c_str());
            while (files_folder_gone()) std::this_thread::sleep_for(std::chrono::milliseconds(250));
            ok = read(why);
        }
        if (g_folder_away.exchange(false)) rt::log("DVD: the disc's folder is back");
    };
    wait_for_folder();
    if (!ok && file_missing(host)) {
        // Development, with part of a disc: FIT_DEV_MISSING_FILES=<list> reads a missing file
        // as zeros and adds its name to the list (once), to find what a scene needs.
        if (const char* list = std::getenv("FIT_DEV_MISSING_FILES")) {
            static std::mutex said_lock;
            static std::set<std::string> said;
            const std::lock_guard l(said_lock);
            if (!said.contains(e.path))
                if (FILE* names = std::fopen(list, "a")) {
                    const bool written = std::fprintf(names, "%s\n", e.path.c_str()) >= 0;
                    const bool closed = std::fclose(names) == 0;
                    if (written && closed) said.insert(e.path);
                }
            std::memset(out, 0, length);
            return true;
        }
        failure = "the game reads " + qilin::utf8_path(host) + ", which isn't there: extract the whole disc (files/ next to sys/)";
        return false;
    }
    // A file shorter than the disc says (an extraction or a copy cut short) is said at once: waiting
    // for it, and calling it a drive that stopped answering, helped nobody.
    if (!ok) {
        std::error_code size_error;
        const uint64_t on_disk = std::filesystem::file_size(host, size_error);
        if (!size_error && on_disk < e.size) {
            failure = qilin::utf8_path(host) + " is " + std::to_string(on_disk) + " bytes, but the disc says " + std::to_string(e.size) +
                      ": the disc's extraction or copy was cut short. Extract the disc again";
            return false;
        }
    }
    // A read that fails from a file that is there is tried again for a few seconds: a folder on a
    // network or USB drive can stop answering for a moment (a drive spinning up, a network hiccup).
    // The game's thread that reads waits, as the console's drive retries a bad sector; only then does
    // the game stop, saying why (as Mario Kart: Double Dash's drive does).
    for (unsigned attempt = 0; !ok && attempt < 6; ++attempt) {
        rt::log("DVD read of %u bytes at %u from %s failed (%s): trying again", length, offset, qilin::utf8_path(host).c_str(), why);
        std::this_thread::sleep_for(std::chrono::milliseconds(100u << attempt));  // 0.1 s, then twice as long: 6.3 s in all
        ok = read(why);
        wait_for_folder();
    }
    if (!ok) failure = "DVD read from " + qilin::utf8_path(host) + ": " + why + " (the folder was removed, or the drive it is on stopped answering)";
    return ok;
}

// Read from the file whose FST start is `start` into guest memory, on the game's thread: what the
// drive would return.
int32_t read_file(Cpu& c, uint32_t start, uint32_t addr, uint32_t length, uint32_t offset, uint32_t prio = 2,
                  const char* kind = "the game waits") {
    const Entry& e = entry_for_read(c, start, addr, length, offset);
    if (length == 0) return 0;
    std::string failure;
    ReadNote note{prio, kind};
    if (!read_bytes(e, rt::guest_ptr(addr), length, offset, failure, note)) rt::fatal(&c, "%s", failure.c_str());
    return static_cast<int32_t>(length);
}

// ---- reads beside the game, as the console's drive reads
// The host's file reads take time the console's drive takes beside the game (60 to 160 ms for an
// archive or a sound bank as a scene starts, seconds from a drive asleep). Made on the game's
// thread, they held every guest thread up for that long, its sound thread with it: the picture stood
// still and the sound skipped. A read now goes to a host thread of its own, into a buffer there; the
// game's thread copies it in and completes it at its next safe point after (a DVDReadAsync's
// callback, a DVDRead's thread woken), while the game's other threads run. One at a time, in the
// drive's order (g_drive_order below), as one drive reads them.
// FIT_DVD_THREAD=0, and FIT_REPLAY (runs the same every time): on the game's thread at the call.
struct ReadJob {
    const Entry* entry = nullptr;
    uint32_t addr = 0, length = 0, offset = 0;
    ReadNote note;
    std::vector<uint8_t> bytes;
    std::string failure;            // not empty: it couldn't be read
    std::atomic<bool> read{false};  // set last by the reader
};
// Never destroyed: the reader waits on the condition variable to the end, and glibc's
// pthread_cond_destroy blocks on one with a waiter if anything runs static destructors.
std::mutex& g_job_lock = *new std::mutex;
std::condition_variable& g_job_cv = *new std::condition_variable;  // the reader has work, or has done it
std::shared_ptr<ReadJob>& g_job = *new std::shared_ptr<ReadJob>;   // what the drive is reading, until it is read
std::atomic<bool> g_job_done{false};  // read, and its interrupt not posted yet
std::atomic<bool> g_reader_started{false};
bool g_read_beside = env_on("FIT_DVD_THREAD", true);
bool reads_beside() { return g_read_beside && !replay(); }

void reader_thread() {
    set_this_thread_priority(Priority::high);  // it mostly waits for the disk; the game waits on it
    for (;;) {
        std::shared_ptr<ReadJob> job;
        {
            std::unique_lock l(g_job_lock);
            while (!g_job) {
                // Idle: the files kept open are closed once it has been so for a while.
                if (g_open_files.size() == 0) {
                    g_job_cv.wait(l, [] { return g_job != nullptr; });
                } else if (!g_job_cv.wait_for(l, OpenFiles::kIdle, [] { return g_job != nullptr; })) {
                    l.unlock();
                    g_open_files.close_idle();
                    l.lock();
                }
            }
            job = g_job;
        }
        job->bytes.resize(job->length);
        if (!read_bytes(*job->entry, job->bytes.data(), job->length, job->offset, job->failure, job->note) && job->failure.empty())
            job->failure = "DVD read failed";
        job->read.store(true, std::memory_order_release);
        {
            const std::lock_guard l(g_job_lock);
            g_job.reset();
            g_job_done.store(true, std::memory_order_release);
        }
        g_job_cv.notify_all();
        wake_idle();  // every guest thread may be waiting for it
    }
}

void drive_interrupt(Cpu& cc);
// The game's thread, at each safe point: the interrupt of the read the reader has finished.
void poll_reader() {
    if (g_job_done.load(std::memory_order_acquire) && g_job_done.exchange(false, std::memory_order_acq_rel)) post_interrupt(drive_interrupt);
}
// (While a read is under way, looked for now and then too, so that a game with every thread
// waiting for it isn't taken for one stuck for good; the reader wakes it before that.)
uint64_t reader_deadline() {
    if (g_job_done.load(std::memory_order_acquire)) return 0;
    if (!g_reader_started.load(std::memory_order_relaxed)) return UINT64_MAX;
    const std::lock_guard l(g_job_lock);
    return g_job ? time_base() + kTimerHz / 100 : UINT64_MAX;
}
// The drive starts on `job`: the only one (g_drive_running).
void give_reader(std::shared_ptr<ReadJob> job) {
    if (!g_reader_started.exchange(true)) rt::needed_thread("the disc's reader thread", reader_thread).detach();  // (runs until the process exits)
    {
        const std::lock_guard l(g_job_lock);
        g_job = std::move(job);
    }
    g_job_cv.notify_all();
}

constexpr uint32_t kCanceled = 10;  // DVD_STATE_CANCELED

struct PendingRead {
    uint64_t id;
    uint32_t callback;
    int32_t result = 0;
    uint32_t prio = 2;
    std::shared_ptr<ReadJob> job;  // what the reader reads for it when its turn comes (none: it was read at the call)
};
std::map<uint32_t, PendingRead> g_pending_reads;  // DVDFileInfo address -> completion still due
uint64_t g_next_read_id = 0;

void finish(uint32_t block, int32_t result) {
    rt::poke32(block + 0x20, result < 0 ? 0 : static_cast<uint32_t>(result));
    rt::poke32(block + 0x0C, result < 0 ? 0xFFFFFFFFu : 0);  // DVD_STATE_END, or FATAL_ERROR
}

// The asynchronous reads waiting for their interrupt, in the order the console's drive ends them
// (block, id). The SDK's drive queue has a list for each of the four priorities (0 the highest);
// when the drive is done with a command (its callback has returned) it takes the oldest of the
// highest priority waiting, and the command it is running is never stopped for a better one. Here
// the first of the list is the one the drive is running: with the reader thread, or, for a read made
// at the call (reads_beside), only its end waiting, with its interrupt posted. The others wait behind it by priority, then in the
// order asked; each interrupt ends its read and posts the next one's. They ended in the order asked
// whatever their priority: a stream's block asked for behind two loads heard of its end after both.
// A read cancelled or whose block was reused is passed over (its interrupt, if it was running, ends
// nothing and starts the next). FIT_DVD_PRIORITY=0: in the order asked, as before (for comparing).
std::deque<std::pair<uint32_t, uint64_t>> g_drive_order;
bool g_drive_running = false;  // the first of g_drive_order is with the reader, or has its interrupt posted
const bool g_by_priority = env_on("FIT_DVD_PRIORITY", true);

bool live(const std::pair<uint32_t, uint64_t>& o) {
    const auto it = g_pending_reads.find(o.first);
    return it != g_pending_reads.end() && it->second.id == o.second;
}
// The drive takes the next read waiting, if any: the reader reads it, or its interrupt is posted.
void start_drive() {
    while (!g_drive_order.empty() && !live(g_drive_order.front())) g_drive_order.pop_front();
    g_drive_running = !g_drive_order.empty();
    if (!g_drive_running) return;
    if (const auto& job = g_pending_reads.at(g_drive_order.front().first).job) give_reader(job);
    else post_interrupt(drive_interrupt);
}
// A synchronous read's place in the drive's queue, while its caller waits (wait_for_drive): no
// DVDFileInfo is at 0. When the drive reaches it, it holds the next read until the caller has
// its answer, as the console's thread is woken by that read's own interrupt, before the next.
constexpr uint32_t kSyncRead = 0;
// The same with the reader: the thread sleeps on a queue key of the runtime's own (from here on,
// below 0x80000000), its read's place in the queue at that key, until its interrupt wakes it.
constexpr uint32_t kSyncKeys = 0x7D000000u, kSyncKeyMask = 0x00FFFFFFu;
bool g_drive_held = false;
void queue_completion(uint32_t block, uint64_t id, uint32_t prio) {
    // Behind the running read, if any, and every one waiting of the same or a better priority.
    const auto from = g_drive_order.begin() + (g_drive_running ? 1 : 0);
    const auto at = std::find_if(from, g_drive_order.end(), [&](const std::pair<uint32_t, uint64_t>& o) {
        return live(o) && g_pending_reads.at(o.first).prio > prio;
    });
    if (at != g_drive_order.end() && g_dvd_trace)
        rt::log("DVD: a read of priority %u goes ahead of %lld waiting%s", prio, static_cast<long long>(g_drive_order.end() - at),
                g_by_priority ? "" : " (it would have)");
    g_drive_order.insert(g_by_priority ? at : g_drive_order.end(), {block, id});
    if (!g_drive_running && !g_drive_held) start_drive();
}
// The running read's end: its block ended and its callback told, then the next read waiting is
// started (a read its callback asks for waits its turn behind those already waiting, by priority).
void drive_interrupt(Cpu& cc) {
    if (g_drive_order.empty()) return void(g_drive_running = false);
    const auto running = g_drive_order.front();
    bool sync_done = false;
    if (const auto it = g_pending_reads.find(running.first); it != g_pending_reads.end() && it->second.id == running.second) {
        const uint32_t fi = running.first, completed = it->second.callback;
        const int32_t n = it->second.result;
        const std::shared_ptr<ReadJob> job = std::move(it->second.job);
        g_pending_reads.erase(it);
        if (job) {  // read by the reader: its bytes into memory now, as the drive's DMA has by its interrupt
            if (!job->failure.empty()) rt::fatal(&cc, "%s", job->failure.c_str());
            if (job->length) std::memcpy(rt::guest_ptr(job->addr), job->bytes.data(), job->length);
        }
        if ((fi & ~kSyncKeyMask) == kSyncKeys) {
            wake_all(cc, fi);  // DVDReadPrio's thread, which finishes its block itself
        } else if (fi == kSyncRead) {
            sync_done = true;
        } else {
            finish(fi, n);
            if (completed) guest_callback(cc, completed, static_cast<uint32_t>(n), fi);
        }
    }
    g_drive_order.pop_front();
    if (sync_done) {
        g_drive_held = true, g_drive_running = false;
        return;
    }
    start_drive();
}
// A synchronous read (DVDReadPrio) waits its turn, as the SDK's is an asynchronous read and a
// sleep: the reads ahead of it in the drive (the running one, and those waiting of the same or a
// better priority) end first, their callbacks told, and one a callback asks for of a better
// priority goes ahead of it too. It returned at once, the reads queued before it still busy and
// their callbacks yet to run, which on a console have run before it returns. From an interrupt's
// work (a callback reading) it can't wait, and reads at once, as before.
void wait_for_drive(Cpu& c, uint32_t prio) {
    if (!g_drive_running || in_interrupt()) return;  // (the drive idle: nothing is ahead of it)
    const uint64_t id = ++g_next_read_id;
    g_pending_reads[kSyncRead] = {id, 0, 0, prio, nullptr};
    queue_completion(kSyncRead, id, prio);
    // Each delivery runs every interrupt posted, those posted meanwhile with them, so one pass
    // normally reaches it; a pass that runs nothing means the drive isn't moving (never expected),
    // and the read goes ahead rather than wait for good.
    while (live({kSyncRead, id}))
        if (!deliver_interrupts_idle(c)) break;
    if (const auto it = g_pending_reads.find(kSyncRead); it != g_pending_reads.end() && it->second.id == id) g_pending_reads.erase(it);
    if (g_drive_held) {
        g_drive_held = false;
        start_drive();  // the next waiting one's interrupt, once the caller goes on
    }
    if (interrupts_enabled()) preempt(c);  // a thread a callback woke, of a better priority, runs first
}

// A read of a block whose read before is still going: that one ends first, its callback told (dropped,
// a game waiting on it waited for good).
void finish_first(Cpu& c, uint32_t fi) {
    if (!g_pending_reads.contains(fi)) return;
    deliver_interrupts(c);
    while (g_pending_reads.contains(fi) && g_drive_running && can_wait()) {
        // (The reader's: waited for here, as the reads in front of it are.)
        {
            std::unique_lock l(g_job_lock);
            g_job_cv.wait_for(l, std::chrono::milliseconds(20), [] { return !g_job; });
        }
        poll_reader();
        deliver_interrupts(c);
    }
}

// ---- the API
void DVDInit(Cpu&) { load_fst(); }

// DVD's file table's place (Wii Fit Plus 8011F920: the pointer DVDInit keeps from the boot
// information's 0x80000038). Its CNT library walks the table itself.
void DVDGetFSTLocation(Cpu& c) { c.r[3] = rt::peek32(0x80000038u); }

// A path the game names, read no further than the console's memory and a length no disc's paths
// reach: an unterminated string (or a bad pointer) read on into the host's memory. None found: -1.
int32_t guest_path_entry(uint32_t at) {
    std::string path;
    for (uint32_t i = 0; i < 1024; ++i) {
        const uint32_t a = (at + i) & 0x3FFFFFFFu;
        if (!(a < 0x01800000u || (a >= 0x10000000u && a < 0x14000000u))) return -1;
        const char ch = static_cast<char>(*rt::guest_ptr(cached_view(at + i)));  // (an uncached view's at its cached one)
        if (!ch) return path_to_entry(path);
        path += ch;
    }
    return -1;
}

void DVDConvertPathToEntrynum(Cpu& c) {
    load_fst();
    c.r[3] = static_cast<uint32_t>(guest_path_entry(c.r[3]));
}

// A scene's own files opened: the simulated board's mapping for the exercise (board::stage_preset;
// controls.cpp takes it with board_preset_auto). Said in the log when it changes. A scene's name is the
// same in both games, and three signs of one starting were seen in the disc log (FIT_DISC_LOG): a file of
// its Stage/<name>/ folder (yoga and strength, Jogging), its language folder's <lang>/<name>/local.carc
// (US/, FU/, SU/...: the menus, Ski Slalom, Ski Jump, Island Cycling), and its Common/<name>/ folder once
// past start-up (Table Tilt, Wii Fit Plus's games). Stage/ alone missed most exercises: their Stage
// folders are empty on both discs. (Wii Fit loads a dozen scenes' Common folders at start-up and keeps
// them: Basic Step opens nothing as it starts, and keeps the mapping it finds.)
void note_stage(const std::string& path) {
    if (g_scene_known.load(std::memory_order_relaxed)) return;  // (the scene itself chooses it: controls.cpp)
    const size_t first = path.find('/');
    if (first == std::string::npos) return;
    const size_t from = first + 1, end = path.find('/', from);
    if (end == std::string::npos) return;
    const std::string_view top = std::string_view(path).substr(0, first), rest = std::string_view(path).substr(end + 1);
    const bool sign = top == "Stage" || (rest == "local.carc" && !top.starts_with("Layout")) ||
                      (top == "Common" && frame_count() > 5 * 60);  // (past the start-up loads, at half a second)
    if (!sign) return;
    const std::string_view name = std::string_view(path).substr(from, end - from);
    const int preset = board::stage_preset(name);
    if (preset == -2) {
        // (Said once a scene: one no mapping names was silent, so a missing one never showed.)
        static std::set<std::string, std::less<>> told;
        if (!name.starts_with("Health") && name != "RPHealthCommon" && told.emplace(name).second)
            rt::log("board: %.*s loaded: no mapping for it, the stick's kept", int(name.size()), name.data());
        return;
    }
    if (preset == g_stage_preset.load(std::memory_order_relaxed)) return;
    g_stage_preset.store(preset, std::memory_order_relaxed);
    g_stage_changes.fetch_add(1, std::memory_order_relaxed);
    rt::log("board: %.*s loaded: %s", int(name.size()), name.data(),
            preset >= 0 ? board::preset_info(board::Preset(preset)).name : "the mapping set");
}

void DVDFastOpen(Cpu& c) {  // (entrynum, fileInfo) -> TRUE, or FALSE for a directory or a bad number
    load_fst();
    const uint32_t n = c.r[3], fi = c.r[4];
    if (n == 0 || n >= g_fst.size() || g_fst[n].dir) {
        c.r[3] = 0;
        return;
    }
    g_pending_reads.erase(fi);
    // FIT_DISC_LOG=1: each file the game opens, with the game's time (which scene loads what, when).
    static const bool disc_log = [] { const char* e = std::getenv("FIT_DISC_LOG"); return e && *e && *e != '0'; }();
    if (disc_log) rt::log("disc: %.1f s: %s", double(frame_count()) / 60.0, g_fst[n].path.c_str());
    note_stage(g_fst[n].path);
    rt::poke32(fi + 0x20, 0);
    rt::poke32(fi + 0x30, g_fst[n].start);
    rt::poke32(fi + 0x34, g_fst[n].size);
    rt::poke32(fi + 0x38, 0);
    rt::poke32(fi + 0x0C, 0);  // DVD_STATE_END
    c.r[3] = 1;
}

void DVDOpen(Cpu& c) {  // (path, fileInfo) -> TRUE, or FALSE if there's no such file
    load_fst();
    const int32_t n = guest_path_entry(c.r[3]);
    c.r[3] = n < 0 ? 0 : static_cast<uint32_t>(n);
    DVDFastOpen(c);
}

void DVDReadPrio(Cpu& c) {  // (fileInfo, addr, length, offset, prio) -> bytes read
    const uint32_t fi = c.r[3], addr = c.r[4], length = c.r[5], offset = c.r[6], prio = std::min(c.r[7], 3u);
    if (reads_beside() && length != 0 && can_wait()) {
        // The SDK's sleeps the thread until the drive's interrupt: so does this one, in its turn
        // among the drive's reads, the game's other threads running meanwhile.
        finish_first(c, fi);
        g_pending_reads.erase(fi);
        auto job = std::make_shared<ReadJob>();
        job->addr = addr, job->length = length, job->offset = offset, job->note.prio = prio;
        job->entry = &entry_for_read(c, rt::peek32(fi + 0x30), job->addr, length, offset);
        static uint32_t next_key = 0;
        const uint32_t key = kSyncKeys | (next_key++ & kSyncKeyMask);
        const uint64_t id = ++g_next_read_id;
        rt::poke32(fi + 0x20, 0);
        rt::poke32(fi + 0x0C, 1);  // busy
        g_pending_reads[key] = {id, 0, static_cast<int32_t>(length), prio, std::move(job)};
        queue_completion(key, id, prio);
        while (live({key, id})) wait_on(c, key);
        finish(fi, static_cast<int32_t>(length));
        c.r[3] = length;
        return;
    }
    wait_for_drive(c, prio);  // (the reads ahead of it in the drive end first)
    if (g_pending_reads.contains(fi)) deliver_interrupts(c);  // (as finish_first, where it can't wait)
    g_pending_reads.erase(fi);
    const int32_t n = read_file(c, rt::peek32(fi + 0x30), addr, length, offset, prio);
    finish(fi, n);
    c.r[3] = static_cast<uint32_t>(n);
}

void DVDReadAsyncPrio(Cpu& c) {  // (fileInfo, addr, length, offset, callback, prio) -> TRUE
    const uint32_t fi = c.r[3], callback = c.r[7];
    // (Another read of a block still busy with one: the first ends first, with its callback, as in
    // DVDReadPrio. Overwritten, its callback never ran and a game waiting on it waited for good.)
    const uint32_t addr = c.r[4], length = c.r[5], offset = c.r[6], prio = std::min(c.r[8], 3u);
    finish_first(c, fi);
    std::shared_ptr<ReadJob> job;
    int32_t n = static_cast<int32_t>(length);
    if (reads_beside() && length != 0) {
        job = std::make_shared<ReadJob>();
        job->addr = addr, job->length = length, job->offset = offset, job->note.prio = prio, job->note.kind = "asynchronous";
        job->entry = &entry_for_read(c, rt::peek32(fi + 0x30), job->addr, length, offset);
    } else {
        n = read_file(c, rt::peek32(fi + 0x30), addr, length, offset, prio, "asynchronous");
    }
    rt::poke32(fi + 0x20, 0);
    rt::poke32(fi + 0x38, callback);
    rt::poke32(fi + 0x0C, 1);  // busy until the "interrupt" says it's done
    const uint64_t id = ++g_next_read_id;
    g_pending_reads[fi] = {id, callback, n, prio, std::move(job)};
    queue_completion(fi, id, prio);  // its interrupt once the drive has ended those ahead of it
    c.r[3] = 1;
}

// The blocks DVDCancelAsync is stopping (the SDK's Canceling flag, for each: one cancel after
// another overwrote the one before, so a second cancel of the first was taken and its callback ran
// twice, and the drive read idle while the first was still stopping).
std::set<uint32_t> g_canceling;

void call_interrupts_off(Cpu& c, uint32_t callback, uint32_t result, uint32_t block) {
    const bool enabled = interrupts_enabled();
    set_interrupts_enabled(false);
    guest_callback(c, callback, result, block);
    set_interrupts_enabled(enabled);
}

// (block, callback) -> TRUE. A read still waiting for its interrupt is taken back: it stays
// busy until that interrupt, which (as the SDK's, once the drive has stopped) sets the block
// canceled, tells the read's callback DVD_RESULT_CANCELED (-3), then the cancel's 0; a second
// cancel of it meanwhile is refused (FALSE), as the SDK's is while Canceling is set (its busy
// case; 800ED9A0 in Beat the Beat's copy). For a block with nothing in flight the callback hears (0, block) at
// once, interrupts off, as the SDK's DVDCancelAsync calls it for an ended, failed or canceled
// block (8013DDC0).
bool cancel_async(Cpu& c, uint32_t block, uint32_t callback) {
    if (rt::peek32(block + 0x0C) == 1 && g_canceling.contains(block)) return false;
    if (rt::peek32(block + 0x0C) == 1) {
        g_canceling.insert(block);
        const auto read = g_pending_reads.extract(block);
        const uint32_t read_callback = read ? read.mapped().callback : 0;
        post_interrupt([read_callback, callback, block](Cpu& cc) {
            g_canceling.erase(block);
            if (!g_pending_reads.contains(block)) rt::poke32(block + 0x0C, kCanceled);  // (unless it reads again)
            if (read_callback) guest_callback(cc, read_callback, 0xFFFFFFFDu, block);
            if (callback) guest_callback(cc, callback, 0, block);
        });
    } else if (callback) {
        call_interrupts_off(c, callback, 0, block);
    }
    return true;
}
void DVDCancelAsync(Cpu& c) { c.r[3] = cancel_async(c, c.r[3], c.r[4]) ? 1 : 0; }
// (block) -> 0, or -1 while DVDCancelAsync is stopping it (the SDK's DVDCancel answers so when its
// DVDCancelAsync refuses). The SDK's sleeps until the drive has stopped, the read's callback
// having heard -3 by then: here the read is taken back and told at once, interrupts off.
void DVDCancel(Cpu& c) {
    const uint32_t block = c.r[3];
    if (rt::peek32(block + 0x0C) == 1 && g_canceling.contains(block)) {
        c.r[3] = 0xFFFFFFFFu;
        return;
    }
    if (rt::peek32(block + 0x0C) == 1) {
        rt::poke32(block + 0x0C, kCanceled);
        const auto read = g_pending_reads.extract(block);
        if (read && read.mapped().callback) call_interrupts_off(c, read.mapped().callback, 0xFFFFFFFDu, block);
    }
    c.r[3] = 0;
}
// (fileInfo) -> TRUE, as the SDK's (Wii Play 8009AC60): DVDCancel of its block (8009F800), whatever
// that answers, so a read still waiting for its interrupt is cancelled and told -3 before it returns.
void DVDClose(Cpu& c) {
    DVDCancel(c);
    c.r[3] = 1;
}

// DVDCheckDiskAsync(block, callback) -> 1: the disc is always in, so the
// check ends at once with result 1, the callback (result, block) at the next
// interrupt as a finished command's is.
void DVDCheckDiskAsync(Cpu& c) {
    const uint32_t block = c.r[3], callback = c.r[4];
    g_pending_reads.erase(block);
    rt::poke32(block + 0x0C, 0);  // DVD_STATE_END
    if (callback) post_interrupt([callback, block](Cpu& cc) { guest_callback(cc, callback, 1, block); });
    c.r[3] = 1;
}

// DVDPrepareDiskAsync(block, DVDDiskID* id, callback) -> 1 (Wii Fit 8011513C, Wii Fit Plus
// 801247A0): a program started from the NAND asks for its disc. The disc is always in, and is the
// one asked for: done, as a check is.
void DVDPrepareDiskAsync(Cpu& c) {
    const uint32_t block = c.r[3], callback = c.r[5];
    g_pending_reads.erase(block);
    rt::poke32(block + 0x0C, 0);  // DVD_STATE_END
    if (callback) post_interrupt([callback, block](Cpu& cc) { guest_callback(cc, callback, 0, block); });
    c.r[3] = 1;
}

// DVDSetAutoFatalMessaging(on) -> the setting before (Wii Fit 8011601C, Wii Fit Plus 801257D0):
// whether a disc error shows the system's fatal message. Disc reads don't fail here.
bool g_auto_fatal_messaging = false;
void DVDSetAutoFatalMessaging(Cpu& c) {
    const bool on = c.r[3] != 0;
    c.r[3] = g_auto_fatal_messaging ? 1 : 0;
    g_auto_fatal_messaging = on;
}

void DVDGetCommandBlockStatus(Cpu& c) {
    deliver_interrupts(c);  // a polling loop: let a pending completion arrive
    const uint32_t s = rt::peek32(c.r[3] + 0x0C);
    c.r[3] = s == 3 ? 1 : s;  // DVD_STATE_COVER_CLOSED reads as busy
}

// The SDK's answers with the executing command's state, which only its interrupt handler moves on:
// busy (1) while a read waits for its interrupt, or a DVDCancelAsync for the one that stops it
// (the canceled read's block stays busy until then too), else idle (0). As on the console, a loop
// polling it with interrupts off waits for good.
void DVDGetDriveStatus(Cpu& c) {
    deliver_interrupts(c);
    c.r[3] = g_pending_reads.empty() && g_canceling.empty() ? 0u : 1u;
}

void DVDSetAutoInvalidation(Cpu& c) {
    const bool was = g_auto_invalidation;
    g_auto_invalidation = c.r[3] != 0;
    c.r[3] = was;
}

const Hle kReplacements[] = {
    {"DVDInit", DVDInit},
    {"DVDConvertPathToEntrynum", DVDConvertPathToEntrynum},
    {"DVDFastOpen", DVDFastOpen},
    {"DVDOpen", DVDOpen},
    {"DVDClose", DVDClose},
    {"DVDReadPrio", DVDReadPrio},
    {"DVDReadAsyncPrio", DVDReadAsyncPrio},
    {"DVDCancel", DVDCancel},
    {"DVDCancelAsync", DVDCancelAsync},
    {"DVDCheckDiskAsync", DVDCheckDiskAsync},
    {"DVDGetFSTLocation", DVDGetFSTLocation},
    {"DVDPrepareDiskAsync", DVDPrepareDiskAsync},
    {"DVDSetAutoFatalMessaging", DVDSetAutoFatalMessaging},
    {"DVDGetCommandBlockStatus", DVDGetCommandBlockStatus},
    {"DVDGetDriveStatus", DVDGetDriveStatus},
    {"DVDSetAutoInvalidation", DVDSetAutoInvalidation},
};

}  // namespace

bool disc_folder_away() { return g_folder_away.load(std::memory_order_relaxed); }

void place_fst() {
    // As the apploader leaves it: the file table at the top of MEM1, under the arena high it was,
    // the arena's top lowered to it, its place and size in the boot information.
    load_fst();
    const uint32_t size = static_cast<uint32_t>(g_fst_image.size());
    const uint32_t top = rt::peek32(0x80000034u);
    // (A file table too large for MEM1 under the arena's top, from a damaged sys/fst.bin, wrapped below
    // guest memory and was copied over the host's.)
    if (top < 0x80004000u || top > 0x81800000u || size > top - 0x80004000u)
        rt::fatal(nullptr, "the disc's file table (sys/fst.bin, %u bytes) doesn't fit in the console's memory: extract the disc again", size);
    const uint32_t at = (top - size) & ~31u;
    std::memcpy(rt::guest_ptr(at), g_fst_image.data(), size);
    rt::poke32(0x80000034u, at);
    rt::poke32(0x80003110u, at);  // (the MEM1 arena's end OSInit takes)
    rt::poke32(0x80000038u, at);
    rt::poke32(0x8000003Cu, size);
}

std::span<const rt::Provided> dvd_replacements() {
    static const auto list = [] {
        add_timer_source(poll_reader, reader_deadline);
        // The files kept open closed once the drive has been idle a while, looked at once a retrace
        // (the reader thread does it once it has started).
        add_timer_source(
            [] {
                static uint32_t looked_at = 0;
                if (g_reader_started.load(std::memory_order_relaxed)) return;
                if (const uint32_t frame = frame_count(); frame != looked_at) looked_at = frame, g_open_files.close_idle();
            },
            [] { return UINT64_MAX; });
        return resolve(kReplacements);
    }();
    return list;
}

}  // namespace fit
