#pragma once
#include <cstdint>
#include <cstddef>
#include <cerrno>
#include <sys/syscall.h>

/* =======================================================================
 *  直接 SVC 指令陷入内核。
 *  ACE 在 libc 的 openat/stat/getdents64/mmap 上做了 inline hook 来观测
 *  我们的行为；走 SVC 既绕过它的 hook，也让我们自己的 hook 不被回读。
 * ======================================================================= */

#define DF_API __attribute__((always_inline)) static inline __attribute__((visibility("hidden")))

namespace df {

DF_API long svc6(long n, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x8 __asm__("x8") = n;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory", "cc");
    return x0;
}
DF_API long svc0(long n) { return svc6(n, 0, 0, 0, 0, 0, 0); }
DF_API long svc1(long n, long a) { return svc6(n, a, 0, 0, 0, 0, 0); }
DF_API long svc2(long n, long a, long b) { return svc6(n, a, b, 0, 0, 0, 0); }
DF_API long svc3(long n, long a, long b, long c) { return svc6(n, a, b, c, 0, 0, 0); }
DF_API long svc4(long n, long a, long b, long c, long d) { return svc6(n, a, b, c, d, 0, 0); }

/* ---- aarch64 syscall 号 ---- */
#ifndef __NR_df_openat
#define __NR_df_openat      56
#define __NR_df_close       57
#define __NR_df_getdents64  61
#define __NR_df_read        63
#define __NR_df_write       64
#define __NR_df_pread64     67
#define __NR_df_pwrite64    68
#define __NR_df_faccessat   48
#define __NR_df_unlinkat    35
#define __NR_df_newfstatat  79
#define __NR_df_readlinkat  78
#define __NR_df_fstat       80
#define __NR_df_mmap        222
#define __NR_df_munmap      215
#define __NR_df_mprotect    122
#define __NR_df_madvise     233
#define __NR_df_ioctl       29
#define __NR_df_ptrace      117
#define __NR_df_kill        129
#define __NR_df_tgkill      131
#define __NR_df_getpid      172
#define __NR_df_gettid      178
#define __NR_df_execve      221
#define __NR_df_statx       291
#endif

DF_API long sys_openat(int df, const char* p, int fl, int mode) {
    return svc4(__NR_df_openat, df, (long)p, fl, mode);
}
DF_API ssize_t sys_read(int fd, void* buf, size_t n) {
    return svc3(__NR_df_read, fd, (long)buf, (long)n);
}
DF_API ssize_t sys_pread64(int fd, void* buf, size_t n, long off) {
    return svc4(__NR_df_pread64, fd, (long)buf, (long)n, off);
}
DF_API int sys_close(int fd) { return (int)svc1(__NR_df_close, fd); }
DF_API long sys_getdents64(int fd, void* dirp, unsigned count) {
    return svc3(__NR_df_getdents64, fd, (long)dirp, count);
}
DF_API long sys_faccessat(int df, const char* p, int mode) {
    return svc3(__NR_df_faccessat, df, (long)p, mode);
}
DF_API long sys_newfstatat(int df, const char* p, void* st, int flags) {
    return svc4(__NR_df_newfstatat, df, (long)p, (long)st, flags);
}
DF_API long sys_unlinkat(int df, const char* p, int flags) {
    return svc3(__NR_df_unlinkat, df, (long)p, flags);
}
DF_API void* sys_mmap(void* a, size_t l, int pr, int fl, int fd, long off) {
    return (void*)svc6(__NR_df_mmap, (long)a, (long)l, pr, fl, fd, off);
}
DF_API int sys_mprotect(void* a, size_t l, int pr) {
    return (int)svc3(__NR_df_mprotect, (long)a, (long)l, pr);
}
DF_API int sys_munmap(void* a, size_t l) {
    return (int)svc2(__NR_df_munmap, (long)a, (long)l);
}
DF_API long sys_ptrace(long r, long p, long a, long d) {
    return svc4(__NR_df_ptrace, r, p, a, d);
}
DF_API int sys_tgkill(int pg, int tid, int sig) {
    return (int)svc3(__NR_df_tgkill, pg, tid, sig);
}
DF_API int sys_gettid() { return (int)svc0(__NR_df_gettid); }

/* 返回负 errno 的调用统一转成正 errno */
DF_API int sys_err(long r) { return (r < 0 && r > -4096) ? (int)-r : 0; }

} // namespace df
