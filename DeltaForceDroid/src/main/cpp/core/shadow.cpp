#include "shadow.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <fcntl.h>
#include <sys/mman.h>

#define LOGS(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/shadow", __VA_ARGS__)

namespace df {
namespace {

constexpr int kMaxEntries = 64;
ShadowEntry g_entries[kMaxEntries];
int         g_n = 0;

/* fd 影子：fd -> 干净文件 */
struct FdShadow {
    int   fd = -1;
    char  path[256];
    size_t size = 0;
    int   cleanFd = -1;     // 打开的原始文件
};
constexpr int kMaxFds = 16;
FdShadow g_fds[kMaxFds];

int find_fd(int fd) {
    for (int i = 0; i < kMaxFds; ++i)
        if (g_fds[i].fd == fd) return i;
    return -1;
}

} // namespace

void shadow_record(uintptr_t addr, const void* orig, size_t len) {
    if (g_n >= kMaxEntries) return;
    g_entries[g_n].addr = addr;
    g_entries[g_n].len = len > 16 ? 16 : len;
    __builtin_memcpy(g_entries[g_n].orig, orig, g_entries[g_n].len);
    ++g_n;
}

bool shadow_lookup(uintptr_t addr, size_t len, void* out) {
    for (int i = 0; i < g_n; ++i) {
        if (g_entries[i].addr == addr && g_entries[i].len == len) {
            __builtin_memcpy(out, g_entries[i].orig, len);
            return true;
        }
    }
    return false;
}

bool shadow_bind_fd(int fd, const char* cleanPath, size_t size) {
    int slot = -1;
    for (int i = 0; i < kMaxFds; ++i)
        if (g_fds[i].fd == -1) { slot = i; break; }
    if (slot < 0) return false;

    int cfd = (int)sys_openat(-100, cleanPath, O_RDONLY | O_CLOEXEC, 0);
    if (cfd < 0) return false;

    g_fds[slot].fd = fd;
    __builtin_strncpy(g_fds[slot].path, cleanPath, sizeof(g_fds[slot].path) - 1);
    g_fds[slot].size = size;
    g_fds[slot].cleanFd = cfd;
    LOGS("shadow fd %d -> %s", fd, cleanPath);
    return true;
}

bool shadow_serve(int fd, void* buf, size_t count, long offset, ssize_t* out) {
    int i = find_fd(fd);
    if (i < 0) return false;
    if (offset < 0 || (size_t)offset >= g_fds[i].size) { *out = 0; return true; }
    size_t n = g_fds[i].size - (size_t)offset;
    if (n > count) n = count;
    ssize_t r = sys_pread64(g_fds[i].cleanFd, buf, n, offset);
    *out = r;
    return true;
}

bool shadow_is_bound(int fd) { return find_fd(fd) >= 0; }

void shadow_dump() {
    for (int i = 0; i < g_n; ++i)
        LOGS("shadow: %lx len=%zu", (unsigned long)g_entries[i].addr, g_entries[i].len);
}

} // namespace df
