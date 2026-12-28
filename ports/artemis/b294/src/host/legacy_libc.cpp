#ifdef ARTEMIS_ORIGINAL_LOADER
// The two SDKs use different libc layouts even for imports with identical
// wasm signatures. The import_name strings refer to the archived JS ABI;
// only the post-linked image, not the intermediate wire.js, can call them.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <limits.h>
#include <sys/stat.h>
#include <emscripten/emscripten.h>
#include <emscripten/html5.h>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <string>

namespace {
// The original loader allocates both names once and keeps their pointers
// valid for the lifetime of the module. Both libc entry paths share them.
char* loaderZoneNames[2]{};

struct WireTime {
    std::int64_t seconds;
    std::uint32_t nanos, padding;
};
struct WireStat {
    std::uint32_t device, unused, inodeLow, mode, links, uid, gid, rdev;
    std::uint64_t padding;
    std::int64_t size;
    std::int32_t blockSize, blocks;
    WireTime access, modify, change;
    std::uint64_t inode;
};
static_assert(offsetof(WireStat, mode) == 12 && offsetof(WireStat, size) == 40);
static_assert(offsetof(WireStat, access) == 56 && sizeof(WireStat) == 112);
static_assert(sizeof(time_t) == 8 && offsetof(std::tm, tm_isdst) == 32);

void translate(const WireStat& in, struct stat& out) {
    out = {};
    out.st_dev = in.device;
    out.st_ino = in.inode;
    out.st_mode = in.mode;
    out.st_nlink = in.links;
    out.st_uid = in.uid;
    out.st_gid = in.gid;
    out.st_rdev = in.rdev;
    out.st_size = in.size;
    out.st_blksize = in.blockSize;
    out.st_blocks = in.blocks;
    out.st_atim = {in.access.seconds, static_cast<long>(in.access.nanos)};
    out.st_mtim = {in.modify.seconds, static_cast<long>(in.modify.nanos)};
    out.st_ctim = {in.change.seconds, static_cast<long>(in.change.nanos)};
}
// Only constant operations and integer addresses cross the JS boundary. The
// archived FS throws positive WASI errno values; musl syscalls take negatives.
int filesystemCall(const char* operation, int fd, const char* path, void* out, unsigned arg) {
    const auto address = [](const void* p) { return std::to_string(reinterpret_cast<std::uintptr_t>(p)); };
    const auto code = std::string("((fd,path,out,arg)=>{try{") + operation +
        "}catch(e){if(!(e instanceof FS.ErrnoError))throw e;return String(-e.errno)}})(" +
        std::to_string(fd) + "," + address(path) + "," + address(out) + "," + std::to_string(arg) + ")";
    const char* result = emscripten_run_script_string(code.c_str());
    if (!result) return -EIO;
    const auto end = result + std::strlen(result);
    int n;
    const auto status = std::from_chars(result, end, n);
    return status.ec == std::errc{} && status.ptr == end ? n : -EIO;
}
} // namespace

extern "C" {
int __syscall_fstat64(int fd, struct stat* result) {
    WireStat data{};
    int status = filesystemCall("const s=SYSCALLS.getStreamFromFD(fd);"
        "return String(SYSCALLS.doStat(()=>s.node.node_ops.getattr(s.node),s.path,out));",
        fd, nullptr, &data, 0);
    if (!status) translate(data, *result);
    return status;
}
int __syscall_newfstatat(int fd, const char* path, struct stat* result, int flags) {
    if (flags & ~(0x100 | 0x800 | 0x1000)) return -EINVAL;
    WireStat data{};
    int status = filesystemCall("const p=SYSCALLS.calculateAt(fd,UTF8ToString(path),!!(arg&4096));"
        "return String(SYSCALLS.doStat((arg&256)?FS.lstat:FS.stat,p,out));",
        fd, path, &data, flags);
    if (!status) translate(data, *result);
    return status;
}
int __syscall_readlinkat(int fd, const char* path, char* destination, std::size_t size) {
    if (!size) return -EINVAL;
    return filesystemCall("const p=SYSCALLS.calculateAt(fd,UTF8ToString(path),false);"
        "const bytes=new TextEncoder().encode(FS.readlink(p)),n=Math.min(arg,bytes.length);"
        "HEAPU8.set(bytes.subarray(0,n),out);return String(n);", fd, path, destination, size);
}

// Override both the musl internal function and its weak public alias, so the
// WASI clock module isn't needed by either libc or the C++ standard library.
int __clock_gettime(clockid_t id, struct timespec* result) {
    if (id < 0 || id > CLOCK_THREAD_CPUTIME_ID) { errno = EINVAL; return -1; }
    const double ms = id == CLOCK_REALTIME ? emscripten_date_now() : emscripten_get_now();
    const auto seconds = static_cast<time_t>(ms / 1000);
    *result = {seconds, static_cast<long>((ms - seconds * 1000.0) * 1000000.0)};
    return 0;
}
int clock_gettime(clockid_t id, struct timespec* result) { return __clock_gettime(id, result); }

__attribute__((import_name("__syscall_stat64"))) int wire_stat(const char*, WireStat*);
__attribute__((import_name("__syscall_lstat64"))) int wire_lstat(const char*, WireStat*);
__attribute__((import_name("_localtime_js"))) void wire_localtime(const time_t*, std::tm*);
__attribute__((import_name("_gmtime_js"))) void wire_gmtime(const time_t*, std::tm*);
__attribute__((import_name("_mktime_js"))) std::int32_t wire_mktime(std::tm*);
__attribute__((import_name("_tzset_js"))) void wire_tzset(long*, int*, char**);

int __syscall_stat64(const char* path, struct stat* result) {
    WireStat data{};
    const int status = wire_stat(path, &data);
    if (!status) translate(data, *result);
    return status;
}
int __syscall_lstat64(const char* path, struct stat* result) {
    WireStat data{};
    const int status = wire_lstat(path, &data);
    if (!status) translate(data, *result);
    return status;
}
int _localtime_js(time_t value, std::tm* result) {
    wire_localtime(&value, result);
    return 0;
}
int _gmtime_js(time_t value, std::tm* result) {
    wire_gmtime(&value, result);
    return 0;
}
time_t _mktime_js(std::tm* value) {
    return wire_mktime(value);
}
// Public musl globals (not all exposed by <ctime> in strict C++ mode).
extern long timezone;
extern int daylight;
extern char* tzname[2];

// Override musl's weak tzset. Its localtime_r reads tzname directly after
// this call; going through the SDK buffers would truncate long names in %Z.
void tzset() {
    wire_tzset(&timezone, &daylight, loaderZoneNames);
    tzname[0] = loaderZoneNames[0];
    tzname[1] = loaderZoneNames[1];
}

// musl can also initialize its own buffers from __tm_to_tzname before
// localtime runs. Keep that ABI bounded, without losing the full names.
void _tzset_js(long* offset, int* hasDst, char* standard, char* summer) {
    wire_tzset(offset, hasDst, loaderZoneNames);
    std::snprintf(standard, TZNAME_MAX + 1, "%s", loaderZoneNames[0] ? loaderZoneNames[0] : "");
    std::snprintf(summer, TZNAME_MAX + 1, "%s", loaderZoneNames[1] ? loaderZoneNames[1] : "");
}
}
#endif
