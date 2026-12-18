#include "memscan.h"
#include "sys.h"
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include <initializer_list>

namespace df {
namespace {

constexpr size_t kMaxRanges = 2048;
MapRange g_ranges[kMaxRanges];
size_t   g_count = 0;

struct ParsedMap { MapRange r; };

} // namespace

bool maps_load() {
    g_count = 0;
    int fd = (int)sys_openat(-100, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return false;

    // 一次读满，避免 ACE 观测到多次 read
    size_t cap = 512 * 1024;
    char*  buf = (char*)sys_mmap(nullptr, cap, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (buf == MAP_FAILED) { sys_close(fd); return false; }

    ssize_t total = 0;
    while (total < (ssize_t)cap - 1) {
        ssize_t n = sys_read(fd, buf + total, cap - 1 - total);
        if (n <= 0) break;
        total += n;
    }
    sys_close(fd);
    if (total <= 0) return false;
    buf[total] = 0;

    char* p = buf;
    while (*p && g_count < kMaxRanges) {
        char* nl = p;
        while (*nl && *nl != '\n') ++nl;

        unsigned long s = 0, e = 0;
        char perms[8] = {0};
        // 格式: start-end perms offset dev inode [path]
        if (sscanf(p, "%lx-%lx %7s", &s, &e, perms) == 3) {
            MapRange& r = g_ranges[g_count];
            r.start = s;
            r.end   = e;
            r.prot  = ((perms[0] == 'r') ? 4 : 0) |
                      ((perms[1] == 'w') ? 2 : 0) |
                      ((perms[2] == 'x') ? 1 : 0);
            r.name[0] = 0;

            // 跳 5 个字段后取路径
            const char* q = p;
            for (int i = 0; i < 5 && q < nl; ) {
                while (q < nl && *q != ' ') ++q;
                while (q < nl && *q == ' ') ++q;
                ++i;
            }
            if (q < nl) {
                size_t len = (size_t)(nl - q);
                if (len > 255) len = 255;
                __builtin_memcpy(r.name, q, len);
                r.name[len] = 0;
            }
            if (r.end > r.start) ++g_count;
        }
        p = (*nl) ? nl + 1 : nl;
    }
    sys_munmap((void*)buf, cap);
    return g_count > 0;
}

size_t maps_count() { return g_count; }
const MapRange* maps_data() { return g_ranges; }

uintptr_t module_base(const char* name) {
    for (size_t i = 0; i < g_count; ++i) {
        if (g_ranges[i].name[0] && __builtin_strstr(g_ranges[i].name, name)) {
            // 取该模块第一段
            uintptr_t base = g_ranges[i].start;
            for (size_t j = 0; j < i; ++j)
                if (__builtin_strstr(g_ranges[j].name, name)) { base = g_ranges[j].start; break; }
            return base;
        }
    }
    return 0;
}

size_t module_size(const char* name) {
    uintptr_t b = module_base(name);
    if (!b) return 0;
    uintptr_t e = b;
    for (size_t i = 0; i < g_count; ++i)
        if (g_ranges[i].name[0] && __builtin_strstr(g_ranges[i].name, name) && g_ranges[i].end > e)
            e = g_ranges[i].end;
    return (size_t)(e - b);
}

uintptr_t module_end(const char* name) {
    uintptr_t b = module_base(name);
    return b ? b + module_size(name) : 0;
}

const char* module_path(const char* name) {
    for (size_t i = 0; i < g_count; ++i)
        if (g_ranges[i].name[0] && __builtin_strstr(g_ranges[i].name, name))
            return g_ranges[i].name;
    return nullptr;
}

static const MapRange* range_of(uintptr_t a) {
    // maps 有序，二分
    size_t lo = 0, hi = g_count;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (g_ranges[mid].end <= a) lo = mid + 1;
        else if (g_ranges[mid].start > a) hi = mid;
        else return &g_ranges[mid];
    }
    return nullptr;
}

bool readable(uintptr_t a, size_t len) {
    if (!a || !len) return false;
    uintptr_t end = a + len;
    if (end < a) return false;
    while (a < end) {
        const MapRange* r = range_of(a);
        if (!r || !(r->prot & 4)) return false;
        a = r->end;
    }
    return true;
}
bool writable(uintptr_t a, size_t len) {
    if (!a || !len) return false;
    const MapRange* r = range_of(a);
    return r && (r->prot & 2);
}
bool executable(uintptr_t a, size_t len) {
    if (!a || !len) return false;
    const MapRange* r = range_of(a);
    return r && (r->prot & 1);
}

uintptr_t read_ptr(uintptr_t a) { uintptr_t v = 0; mem_read(a, v); return v; }
float     read_f32(uintptr_t a) { float v = 0; mem_read(a, v); return v; }
int32_t   read_i32(uintptr_t a) { int32_t v = 0; mem_read(a, v); return v; }
uint8_t   read_u8(uintptr_t a)  { uint8_t v = 0; mem_read(a, v); return v; }

bool read_buf(uintptr_t a, void* dst, size_t len) {
    if (!readable(a, len)) return false;
    __builtin_memcpy(dst, (const void*)a, len);
    return true;
}
bool write_buf(uintptr_t a, const void* src, size_t len) {
    if (!readable(a, len)) return false;
    uintptr_t pg = a & ~0xFFFULL;
    uintptr_t pgend = (a + len + 0xFFF) & ~0xFFFULL;
    sys_mprotect((void*)pg, pgend - pg, PROT_READ | PROT_WRITE | PROT_EXEC);
    __builtin_memcpy((void*)a, src, len);
    __builtin___clear_cache((char*)a, (char*)(a + len));
    return true;
}

void read_cstr(uintptr_t a, char* out, size_t cap) {
    if (!cap) return;
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        if (!readable(a + i, 1)) break;
        char c = *(const char*)(a + i);
        out[i] = c;
        if (!c) return;
    }
    out[i] = 0;
}

uintptr_t follow(uintptr_t base, std::initializer_list<uint64_t> chain) {
    uintptr_t p = base;
    for (uint64_t off : chain) {
        if (!p) return 0;
        p = read_ptr(p + off);
    }
    return p;
}

/* ---------------- 特征码 ---------------- */

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

struct PatByte { uint8_t v; bool wild; };

static size_t parse_pattern(const char* s, PatByte* out, size_t cap) {
    size_t n = 0;
    while (*s && n < cap) {
        while (*s == ' ') ++s;
        if (!*s) break;
        if (s[0] == '?' && s[1] == '?') { out[n++] = {0, true}; s += 2; continue; }
        int hi = hexval(s[0]);
        if (hi < 0) { ++s; continue; }
        int lo = hexval(s[1]);
        if (lo < 0) { ++s; continue; }
        out[n++] = {(uint8_t)((hi << 4) | lo), false};
        s += 2;
    }
    return n;
}

uintptr_t scan_aob(const char* pattern, uintptr_t start, size_t size) {
    PatByte pat[256];
    size_t  pn = parse_pattern(pattern, pat, 256);
    if (pn < 4) return 0;

    // 只在可读区段内扫
    uintptr_t a = start, end = start + size;
    while (a < end) {
        const MapRange* r = range_of(a);
        if (!r) { a += 0x1000; continue; }
        if (!(r->prot & 4)) { a = r->end; continue; }

        uintptr_t segEnd = r->end < end ? r->end : end;
        const uint8_t* p = (const uint8_t*)a;
        const uint8_t* lim = (const uint8_t*)(segEnd - pn);
        for (; p <= lim; ++p) {
            if (!pat[0].wild && p[0] != pat[0].v) continue;
            size_t i = 1;
            for (; i < pn; ++i)
                if (!pat[i].wild && p[i] != pat[i].v) break;
            if (i == pn) return (uintptr_t)p;
        }
        a = segEnd;
    }
    return 0;
}

uintptr_t scan_aob_module(const char* pattern, const char* module, int prot) {
    uintptr_t base = module_base(module);
    if (!base) return 0;
    for (size_t i = 0; i < g_count; ++i) {
        if (!g_ranges[i].name[0] || !__builtin_strstr(g_ranges[i].name, module)) continue;
        if (prot && (g_ranges[i].prot & prot) != prot) continue;
        uintptr_t hit = scan_aob(pattern, g_ranges[i].start,
                                 g_ranges[i].end - g_ranges[i].start);
        if (hit) return hit;
    }
    return 0;
}

uintptr_t scan_aob_pattern_module(const char* pattern, const char* module) {
    return scan_aob_module(pattern, module, 5);
}

/* 解析 ADRP + (ADD|LDR) 立即数对：常用于拿 GWorld / GNames 这种全局 */
uintptr_t resolve_adrp_pair(uintptr_t insn_addr) {
    uint32_t adrp = 0, next = 0;
    if (!mem_read(insn_addr, adrp) || !mem_read(insn_addr + 4, next)) return 0;
    if ((adrp & 0x9F000000u) != 0x90000000u) return 0;

    int64_t immlo = (adrp >> 29) & 0x3;
    int64_t immhi = (adrp >> 5) & 0x7FFFF;
    int64_t imm = (immhi << 2) | immlo;
    if (imm & (1LL << 20)) imm -= (1LL << 21);
    uintptr_t page = (insn_addr & ~0xFFFULL) + (imm << 12);

    // ADD Xd, Xn, #imm12
    if ((next & 0x7F800000u) == 0x11000000u) {
        uint32_t sh = (next >> 22) & 1;
        uint32_t imm12 = (next >> 10) & 0xFFF;
        return page + (sh ? (imm12 << 12) : imm12);
    }
    // LDR Xt, [Xn, #imm12]
    if ((next & 0xFFC00000u) == 0xF9400000u) {
        return page + ((next >> 10) & 0xFFF) * 8;
    }
    return page;
}

} // namespace df
