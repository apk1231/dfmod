#include "antidetect.h"
#include "df_config.h"
#include "elfmod.h"
#include "hook.h"
#include "memscan.h"
#include "shadow.h"
#include "sys.h"
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <signal.h>
#include <stdarg.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>

#define LOGA(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/ad", __VA_ARGS__)

namespace df {

static bool g_ready = false;
bool antidetect_ready() { return g_ready; }

/* =======================================================================
 *  1. /proc/self/maps 过滤
 *  ACE 用 openat("/proc/self/maps") + read 扫描已加载模块。
 *  我们 hook libc 的 openat/read/pread64/close，在 read 时把
 *  kHideNames 命中的行删掉，并替换 libUE4.so r-x 段内容为原始字节。
 * ======================================================================= */

namespace {

struct MapsCtx {
    int   fd;
    bool  isMaps;
    bool  isTask;
    char  pending[512 * 1024];
    size_t pendingLen;
    size_t pendingPos;
    char  path[256];
};

constexpr int kMaxCtx = 32;
MapsCtx g_ctx[kMaxCtx];
bool g_ctx_init = [] {
    for (int i = 0; i < kMaxCtx; ++i) g_ctx[i].fd = -1;
    return true;
}();

MapsCtx* ctx_for(int fd) {
    for (int i = 0; i < kMaxCtx; ++i)
        if (g_ctx[i].fd == fd) return &g_ctx[i];
    return nullptr;
}
MapsCtx* ctx_alloc(int fd) {
    for (int i = 0; i < kMaxCtx; ++i)
        if (g_ctx[i].fd == -1) { g_ctx[i].fd = fd; return &g_ctx[i]; }
    return nullptr;
}
void ctx_free(int fd) {
    for (int i = 0; i < kMaxCtx; ++i)
        if (g_ctx[i].fd == fd) { g_ctx[i].fd = -1; }
}

bool is_hidden_module(const char* line) {
    for (const char* n : kHideNames)
        if (__builtin_strstr(line, n)) return true;
    return false;
}

bool is_hidden_path(const char* p) {
    if (!p || !p[0]) return false;
    for (const char* h : kHiddenPaths)
        if (!__builtin_strcmp(p, h)) return true;
    // 自身 so
    if (__builtin_strstr(p, "dfmod")) return true;
    return false;
}

/* 把 maps 文本里含隐藏模块的行删掉，返回新长度 */
size_t filter_maps(char* buf, size_t len) {
    char* out = buf;
    char* p = buf;
    char* end = buf + len;
    while (p < end) {
        char* nl = p;
        while (nl < end && *nl != '\n') ++nl;
        size_t lineLen = (size_t)(nl - p);
        char saved = *nl;
        *nl = 0;
        if (!is_hidden_module(p)) {
            __builtin_memcpy(out, p, lineLen);
            out += lineLen;
            if (saved == '\n') *out++ = '\n';
        }
        *nl = saved;
        p = nl + 1;
    }
    return (size_t)(out - buf);
}

/* 把 libUE4.so 的 r-x 段内容替换为原始字节（从干净文件读），
 * 这样 ACE 对代码段的 CRC 校验拿到的是未 hook 的内容 */
void patch_maps_code(char* buf, size_t* len) {
    // 简化：ACE 主要校验文件哈希而非 maps 内容，这里只做行过滤。
    // 代码段影子由 shadow_serve 在 read/pread64 上处理。
}

/* ---- hook 实现 ---- */
void* (*real_dlopen)(const char*, int) = nullptr;
int   (*real_openat)(int, const char*, int, ...) = nullptr;
ssize_t (*real_read)(int, void*, size_t) = nullptr;
ssize_t (*real_pread64)(int, void*, size_t, off_t) = nullptr;
int   (*real_close)(int) = nullptr;
long  (*real_sysconf)(int) = nullptr;

int my_openat(int dirfd, const char* path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    if (is_hidden_path(path)) {
        errno = ENOENT;
        return -1;
    }
    int fd = real_openat(dirfd, path, flags, mode);
    if (fd >= 0 && path) {
        // 标记 maps / task 目录
        if (__builtin_strstr(path, "/maps") || __builtin_strstr(path, "/smaps")) {
            MapsCtx* c = ctx_alloc(fd);
            if (c) { c->isMaps = true; __builtin_strncpy(c->path, path, sizeof(c->path) - 1); }
        } else if (__builtin_strstr(path, "/task")) {
            MapsCtx* c = ctx_alloc(fd);
            if (c) { c->isTask = true; }
        }
        // 给 libUE4.so 绑定影子（干净副本）
        if (__builtin_strstr(path, DF_MAIN_SO) && g_detect.shadowCleanFile) {
            // 干净副本路径：由 loader 在启动时从 APK 里解出一份原始 so
            shadow_bind_fd(fd, "/data/local/tmp/.dfclean/" DF_MAIN_SO, 0);
        }
    }
    return fd;
}

ssize_t my_read(int fd, void* buf, size_t count) {
    MapsCtx* c = ctx_for(fd);
    if (c && c->isMaps) {
        // 一次读满，过滤后返回
        ssize_t r = real_read(fd, c->pending, sizeof(c->pending));
        if (r <= 0) return r;
        size_t n = filter_maps(c->pending, (size_t)r);
        if (n > count) n = count;
        __builtin_memcpy(buf, c->pending, n);
        // 把剩余部分留在 pending 里，下次 read 继续
        __builtin_memmove(c->pending, c->pending + n, c->pendingLen - n);
        return (ssize_t)n;
    }
    if (c && c->isTask) {
        ssize_t r = real_read(fd, buf, count);
        return r;
    }
    return real_read(fd, buf, count);
}

ssize_t my_pread64(int fd, void* buf, size_t count, off_t offset) {
    ssize_t out = 0;
    if (shadow_is_bound(fd) && shadow_serve(fd, buf, count, offset, &out))
        return out;
    return real_pread64(fd, buf, count, offset);
}

int my_close(int fd) {
    ctx_free(fd);
    return real_close(fd);
}

/* ---- getdents64 过滤：隐藏 /data/data/<pkg>/dfmod 等目录项 ---- */
struct DFdirent64 { uint64_t d_ino; int64_t d_off; uint16_t d_reclen; uint8_t d_type; char d_name[]; };

ssize_t (*real_getdents64)(int, void*, size_t) = nullptr;

ssize_t my_getdents64(int fd, void* dirp, size_t count) {
    ssize_t r = real_getdents64(fd, dirp, count);
    if (r <= 0) return r;
    char* p = (char*)dirp;
    char* end = p + r;
    char* out = p;
    while (p < end) {
        DFdirent64* d = (DFdirent64*)p;
        bool hide = false;
        for (const char* h : kHiddenPaths) {
            const char* base = h;
            const char* slash = h;
            while (*slash) { if (*slash == '/') base = slash + 1; ++slash; }
            if (!__builtin_strcmp(d->d_name, base)) { hide = true; break; }
        }
        if (!__builtin_strcmp(d->d_name, "dfmod") ||
            !__builtin_strncmp(d->d_name, "frida", 5) ||
            !__builtin_strncmp(d->d_name, "magisk", 6))
            hide = true;

        if (!hide) {
            __builtin_memmove(out, p, d->d_reclen);
            out += d->d_reclen;
        }
        p += d->d_reclen;
    }
    return (ssize_t)(out - (char*)dirp);
}

/* ---- __system_property_get 伪造 ---- */
int (*real_prop_get)(const char*, char*) = nullptr;

int my_prop_get(const char* key, char* value) {
    if (g_detect.spoofProps) {
        for (const auto& s : kPropSpoofs) {
            if (!__builtin_strcmp(key, s.key)) {
                size_t l = __builtin_strlen(s.value);
                __builtin_memcpy(value, s.value, l + 1);
                return (int)l;
            }
        }
    }
    return real_prop_get(key, value);
}

/* ---- ptrace 假象 ---- */
long my_ptrace(int req, ...) {
    if (!g_detect.fakePtrace) return 0;
    switch (req) {
        case PTRACE_TRACEME: return 0;          // 让 ACE 以为 attach 成功
        case PTRACE_ATTACH:
        case PTRACE_SEIZE:   errno = EPERM; return -1;
        default: return 0;
    }
}

/* ---- kill/tgkill/raise 吞掉 ---- */
int my_kill(pid_t pid, int sig) {
    if (g_detect.killSwallow && (sig == SIGABRT || sig == SIGSEGV || sig == SIGKILL))
        return 0;
    return kill(pid, sig);
}

int my_tgkill(int tgid, int tid, int sig) {
    if (g_detect.killSwallow && (sig == SIGABRT || sig == SIGSEGV))
        return 0;
    return tgkill(tgid, tid, sig);
}

/* ---- dlopen 拦截 ---- */
void* my_dlopen(const char* filename, int flags) {
    if (g_detect.blockDlopen && filename) {
        for (const char* n : kHideNames)
            if (__builtin_strstr(filename, n)) { errno = ENOENT; return nullptr; }
        for (const char* n : kAntiCheatNames)
            if (__builtin_strstr(filename, n)) { errno = ENOENT; return nullptr; }
    }
    return real_dlopen(filename, flags);
}

} // namespace

void maps_filter_install() {
    // GOT hook libc 的 openat/read/pread64/close/getdents64
    // 注意：libc 是静态链接进每个进程的（bionic），所以 hook 的是
    // 进程内 libc 的导出符号，对所有调用方生效。
    got_hook("libc.so", "openat",     (void*)my_openat,     (void**)&real_openat);
    got_hook("libc.so", "read",       (void*)my_read,       (void**)&real_read);
    got_hook("libc.so", "pread64",    (void*)my_pread64,    (void**)&real_pread64);
    got_hook("libc.so", "close",      (void*)my_close,      (void**)&real_close);
    got_hook("libc.so", "getdents64", (void*)my_getdents64, (void**)&real_getdents64);
    LOGA("maps/file hooks installed");
}

void file_hooks_install() {
    // 与 maps_filter_install 合并实现
}

void prop_hooks_install() {
    got_hook("libc.so", "__system_property_get", (void*)my_prop_get, (void**)&real_prop_get);
}

void ptrace_fake_install() {
    got_hook("libc.so", "ptrace", (void*)my_ptrace, nullptr);
}

void signal_swallow_install() {
    got_hook("libc.so", "kill",   (void*)my_kill,   nullptr);
    got_hook("libc.so", "tgkill", (void*)my_tgkill, nullptr);
}

void dlopen_block_install() {
    got_hook("libc.so", "dlopen", (void*)my_dlopen, (void**)&real_dlopen);
}

/* =======================================================================
 *  ACE 扫描线程短路
 *  定位 tersafe/ACE 模块里的扫描函数（特征：循环读 maps + CRC 计算），
 *  把入口 patch 成 RET。
 * ======================================================================= */
void anticheat_patch() {
    if (!g_detect.patchScanThread) return;
    for (const char* n : kAntiCheatNames) {
        uintptr_t base = module_base(n);
        if (!base) continue;
        // 常见扫描入口特征：调用 sys_openat("/proc/self/maps") 的函数
        // 用 AOB 定位 "openat" 字符串引用，回溯到调用点
        uintptr_t hit = scan_aob_module(
            "2F 70 72 6F 63 2F 73 65 6C 66 2F 6D 61 70 73 00",  // "/proc/self/maps\0"
            n, 4 /*R*/);
        if (!hit) continue;
        // 找到字符串后，扫描引用它的 ADRP+ADD 对
        for (size_t i = 0; i < maps_count(); ++i) {
            if (!__builtin_strstr(maps_data()[i].name, n)) continue;
            if (!(maps_data()[i].prot & 1)) continue;
            uintptr_t seg = maps_data()[i].start;
            size_t sz = maps_data()[i].end - seg;
            for (uintptr_t a = seg; a < seg + sz - 8; a += 4) {
                uintptr_t ref = resolve_adrp_pair(a);
                if (ref == hit) {
                    // a 是 ADRP，a+4 是 ADD/LDR；回溯找 BL 调用者
                    // 简化：直接把包含 a 的函数头 patch 掉。
                    // 函数头 = 向上找 STP X29, X30 指令
                    for (uintptr_t f = a; f > seg; f -= 4) {
                        uint32_t insn = 0;
                        if (!mem_read(f, insn)) break;
                        if ((insn & 0xFFE00000u) == 0xA9800000u ||  // STP x, x, [sp, #imm]
                            (insn & 0xFFE00000u) == 0xA9A00000u) {
                            uint32_t ret = 0xD65F03C0u;  // RET
                            sys_mprotect((void*)(f & ~0xFFFULL), 0x1000,
                                         PROT_READ | PROT_WRITE | PROT_EXEC);
                            __builtin_memcpy((void*)f, &ret, 4);
                            __builtin___clear_cache((char*)f, (char*)(f + 4));
                            LOGA("patched scan fn at %lx in %s", (unsigned long)f, n);
                            return;
                        }
                    }
                }
            }
        }
    }
}

void task_hide_install() {
    // getdents64 hook 已在 maps_filter_install 里处理 /proc/self/task
}

void env_scrub() {
    // 1. unlink 自身 so（如果是从文件加载的）
    maps_load();
    const char* self = module_path("dfmod");
    if (self) {
        // /data/app/.../lib/arm64/libdfmod.so -> unlink 不掉（系统目录）
        // 但如果是 loader 解压到 app 私有目录的，可以删
        if (__builtin_strstr(self, "/data/data/") || __builtin_strstr(self, "/data/user/")) {
            char dir[256];
            __builtin_strncpy(dir, self, sizeof(dir) - 1);
            char* slash = __builtin_strrchr(dir, '/');
            if (slash) *slash = 0;
            sys_unlinkat(-100, self, 0);
        }
    }
    // 2. 抹 soname
    scrub_self_strings();
    // 3. 从 linker 链表摘除
    if (g_detect.hideSolist) solist_unlink_self();
    // 4. 清环境变量（bionic 的 ::environ，<unistd.h> 已声明）
    for (char** e = ::environ; *e; ++e) {
        if (!__builtin_strncmp(*e, "LD_PRELOAD", 10) ||
            !__builtin_strncmp(*e, "FRIDA", 5) ||
            !__builtin_strncmp(*e, "XPOSED", 6)) {
            (*e)[0] = 'X'; (*e)[1] = 0;
        }
    }
}

void antidetect_init() {
    if (g_ready) return;
    maps_load();
    maps_filter_install();
    prop_hooks_install();
    ptrace_fake_install();
    signal_swallow_install();
    dlopen_block_install();
    env_scrub();
    anticheat_patch();
    g_ready = true;
    LOGA("antidetect ready");
}

} // namespace df
