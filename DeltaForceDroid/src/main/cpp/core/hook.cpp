#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/ucontext.h>
#include <unistd.h>
#include <linux/perf_event.h>
#ifndef HW_BREAKPOINT_W
#define HW_BREAKPOINT_W 1u   /* uapi 头缺失时的兜底定义 */
#define HW_BREAKPOINT_R 2u
#define HW_BREAKPOINT_X 4u
#endif

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "dfmod", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  ARM64 内联 hook
 * ======================================================================= */

namespace {

struct Trampoline {
    uint8_t  code[64];
    size_t   len;
    uintptr_t target;
};

// RWX 页池：先 RW 写入，再 mprotect 成 RX，避免出现 RWX 段被扫描
struct PagePool {
    uint8_t* base = nullptr;
    size_t   used = 0;
    size_t   cap  = 0;

    uint8_t* alloc(size_t n) {
        if (!base || used + n > cap) {
            size_t want = 0x1000;
            void* p = sys_mmap(nullptr, want, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (p == MAP_FAILED) return nullptr;
            base = (uint8_t*)p;
            used = 0;
            cap  = want;
        }
        uint8_t* r = base + used;
        used += (n + 15) & ~size_t(15);
        return r;
    }
    void seal() {
        if (base && used)
            sys_mprotect(base, cap, PROT_READ | PROT_EXEC);
    }
};

PagePool g_pool;

struct Fixup { uint32_t insn; uintptr_t at; };

// 把被覆盖的指令搬到 trampoline，处理 PC 相关指令
static size_t relocate(const uint8_t* src, size_t bytes, uint8_t* dst,
                       uintptr_t srcAddr, uintptr_t dstAddr) {
    size_t done = 0;
    while (done < bytes) {
        uint32_t insn;
        __builtin_memcpy(&insn, src + done, 4);
        uintptr_t at = srcAddr + done;
        uintptr_t to = dstAddr + done;

        bool patched = false;

        // B / BL
        if ((insn & 0x7C000000u) == 0x14000000u) {
            int64_t off = (int32_t)(insn & 0x03FFFFFFu) << 2;
            if (off & (1LL << 27)) off -= (1LL << 28);
            int64_t newOff = (int64_t)(at + off) - (int64_t)to;
            if ((newOff & 3) == 0 && newOff >= -(1LL << 27) && newOff < (1LL << 27)) {
                insn = (insn & 0xFC000000u) | (uint32_t)(((newOff >> 2) & 0x03FFFFFFu));
                patched = true;
            }
        }
        // B.cond
        else if ((insn & 0xFF000010u) == 0x54000000u) {
            int64_t off = (int64_t)(int8_t)((insn >> 5) & 0x7F) << 2;
            int64_t newOff = (int64_t)(at + off) - (int64_t)to;
            if ((newOff & 3) == 0 && newOff >= -0x100 && newOff < 0x100) {
                insn = (insn & 0xFFFFFF00u) | (uint32_t)(((newOff >> 2) & 0x7F) << 5);
                patched = true;
            }
        }
        // CBZ / CBNZ
        else if ((insn & 0x7E000000u) == 0x34000000u) {
            int64_t off = (int64_t)(int32_t)((insn >> 5) & 0x7FFFF) << 2;
            if (off & (1LL << 20)) off -= (1LL << 21);
            int64_t newOff = (int64_t)(at + off) - (int64_t)to;
            if ((newOff & 3) == 0 && newOff >= -(1LL << 20) && newOff < (1LL << 20)) {
                insn = (insn & 0xFFE00000u) | (uint32_t)(((newOff >> 2) & 0x7FFFF) << 5);
                patched = true;
            }
        }
        // ADRP
        else if ((insn & 0x9F000000u) == 0x90000000u) {
            int64_t immlo = (insn >> 29) & 0x3;
            int64_t immhi = (insn >> 5) & 0x7FFFF;
            int64_t imm = (immhi << 2) | immlo;
            if (imm & (1LL << 20)) imm -= (1LL << 21);
            uintptr_t page = (at & ~0xFFFULL) + (imm << 12);
            int64_t newImm = ((int64_t)(page & ~0xFFFULL) - (int64_t)(to & ~0xFFFULL)) >> 12;
            if (newImm >= -(1LL << 20) && newImm < (1LL << 20)) {
                uint32_t u = (uint32_t)newImm & 0x1FFFFF;
                insn = (insn & 0x9F00001Fu) | ((u & 3) << 29) | ((u >> 2) << 5);
                patched = true;
            }
        }
        // ADR
        else if ((insn & 0x9F000000u) == 0x10000000u) {
            int64_t immlo = (insn >> 29) & 0x3;
            int64_t immhi = (insn >> 5) & 0x7FFFF;
            int64_t imm = (immhi << 2) | immlo;
            if (imm & (1LL << 20)) imm -= (1LL << 21);
            int64_t newImm = (int64_t)(at + imm) - (int64_t)to;
            if (newImm >= -(1LL << 20) && newImm < (1LL << 20)) {
                uint32_t u = (uint32_t)newImm & 0x1FFFFF;
                insn = (insn & 0x9F00001Fu) | ((u & 3) << 29) | ((u >> 2) << 5);
                patched = true;
            }
        }
        // LDR (literal)
        else if ((insn & 0x3B000000u) == 0x18000000u) {
            int64_t off = (int64_t)(int32_t)(insn & 0x00FFFFE0u) >> 5 << 2;
            int64_t newOff = (int64_t)(at + off) - (int64_t)to;
            if ((newOff & 3) == 0 && newOff >= -(1LL << 20) && newOff < (1LL << 20)) {
                insn = (insn & 0xFF00000Fu) | (uint32_t)(((newOff >> 2) & 0x7FFFF) << 5);
                patched = true;
            }
        }

        if (!patched) {
            // 无法重定位的 PC 相关指令：放弃 hook
            LOG("hook: cannot relocate insn %08x at %lx", insn, (unsigned long)at);
            return 0;
        }
        __builtin_memcpy(dst + done, &insn, 4);
        done += 4;
    }
    return done;
}

} // namespace

bool hook_install(uintptr_t target, void* replace, void** trampoline) {
    if (!target || !replace) return false;
    if (!readable(target, 16) || !executable(target, 16)) return false;

    // 1. 分配 trampoline：原指令 + 跳回 target+16
    uint8_t* tr = g_pool.alloc(64);
    if (!tr) return false;

    // 先读出原 16 字节（可能跨页，逐条读）
    uint8_t orig[16];
    if (!read_buf(target, orig, 16)) return false;

    // 2. 搬运并重定位前 N 条指令（凑够 >= 16 字节）
    size_t moved = 0;
    while (moved < 16) {
        uint32_t insn;
        __builtin_memcpy(&insn, orig + moved, 4);
        // 遇到无条件 B/BL 直接结束（后面是跳板，不需要搬）
        if ((insn & 0x7C000000u) == 0x14000000u) break;
        moved += 4;
    }
    size_t rel = relocate(orig, moved, tr, target, (uintptr_t)tr);
    if (!rel) return false;

    // 3. trampoline 尾部跳回 target + rel
    uint32_t back[2] = {
        0x58000050u,               // LDR X16, [PC, #8]
        0xD61F0200u,               // BR X16
    };
    __builtin_memcpy(tr + rel, back, 8);
    uintptr_t backAddr = target + rel;
    __builtin_memcpy(tr + rel + 8, &backAddr, 8);
    __builtin___clear_cache((char*)tr, (char*)(tr + rel + 16));

    // 4. 改写目标：LDR X16,#8; BR X16; .quad replace
    uint8_t patch[16];
    uint32_t p1[2] = { 0x58000050u, 0xD61F0200u };
    __builtin_memcpy(patch, p1, 8);
    uintptr_t rp = (uintptr_t)replace;
    __builtin_memcpy(patch + 8, &rp, 8);

    // mprotect 目标页可写（目标通常在 r-x 段）
    uintptr_t pg = target & ~0xFFFULL;
    sys_mprotect((void*)pg, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC);
    __builtin_memcpy((void*)target, patch, 16);
    __builtin___clear_cache((char*)target, (char*)(target + 16));

    if (trampoline) *trampoline = tr;
    LOG("hook: %lx -> %p (tramp %p, moved %zu)", (unsigned long)target, replace, tr, rel);
    return true;
}

bool hook_install_named(uintptr_t target, void* replace, void** trampoline, const char* tag) {
    (void)tag;
    return hook_install(target, replace, trampoline);
}

void hook_patch_jump(uintptr_t target, uintptr_t dst) {
    uint8_t patch[16];
    uint32_t p1[2] = { 0x58000050u, 0xD61F0200u };
    __builtin_memcpy(patch, p1, 8);
    __builtin_memcpy(patch + 8, &dst, 8);
    uintptr_t pg = target & ~0xFFFULL;
    sys_mprotect((void*)pg, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC);
    __builtin_memcpy((void*)target, patch, 16);
    __builtin___clear_cache((char*)target, (char*)(target + 16));
}

bool hook_remove(uintptr_t target) {
    // 简化实现：恢复由调用方保存的原始字节
    // 完整实现见 shadow.cpp 的 ShadowCopy
    return false;
}

/* =======================================================================
 *  GOT / PLT hook
 * ======================================================================= */

static uintptr_t find_sym_in_dynsym(uintptr_t base, const char* name) {
    // 遍历 PT_DYNAMIC 找 DT_SYMTAB / DT_STRTAB / DT_HASH|DT_GNU_HASH
    Elf64_Ehdr* eh = (Elf64_Ehdr*)base;
    if (!readable((uintptr_t)eh, sizeof(*eh))) return 0;
    Elf64_Phdr* ph = (Elf64_Phdr*)(base + eh->e_phoff);
    Elf64_Dyn*  dyn = nullptr;
    size_t      dynN = 0;
    for (int i = 0; i < eh->e_phnum; ++i) {
        if (ph[i].p_type == PT_DYNAMIC) {
            dyn = (Elf64_Dyn*)(base + ph[i].p_vaddr);
            dynN = ph[i].p_memsz / sizeof(Elf64_Dyn);
        }
    }
    if (!dyn) return 0;

    Elf64_Sym*  symtab = nullptr;
    const char* strtab = nullptr;
    for (size_t i = 0; i < dynN && dyn[i].d_tag != DT_NULL; ++i) {
        if (dyn[i].d_tag == DT_SYMTAB)  symtab = (Elf64_Sym*)(base + dyn[i].d_un.d_ptr);
        if (dyn[i].d_tag == DT_STRTAB)  strtab = (const char*)(base + dyn[i].d_un.d_ptr);
    }
    if (!symtab || !strtab) return 0;

    // 通过 GNU hash 拿符号数量（简化：扫到 strtab 之前）
    uintptr_t symEnd = (uintptr_t)strtab;
    size_t    symCount = (symEnd - (uintptr_t)symtab) / sizeof(Elf64_Sym);
    if (symCount > 65536) symCount = 65536;

    for (size_t i = 0; i < symCount; ++i) {
        const char* n = strtab + symtab[i].st_name;
        if (n[0] && !__builtin_strcmp(n, name) && symtab[i].st_value)
            return base + symtab[i].st_value;
    }
    return 0;
}

uintptr_t sym_in_module(const char* module, const char* symbol) {
    uintptr_t base = module_base(module);
    if (!base) return 0;
    // 先试 dlsym（RTLD_NOLOAD 拿 handle）
    void* h = dlopen(module, RTLD_NOW | RTLD_NOLOAD);
    if (h) {
        void* p = dlsym(h, symbol);
        if (p) return (uintptr_t)p;
    }
    return find_sym_in_dynsym(base, symbol);
}

bool got_hook(const char* module, const char* symbol, void* replace, void** original) {
    uintptr_t base = module_base(module);
    if (!base) return false;

    Elf64_Ehdr* eh = (Elf64_Ehdr*)base;
    if (!readable((uintptr_t)eh, sizeof(*eh))) return false;
    Elf64_Phdr* ph = (Elf64_Phdr*)(base + eh->e_phoff);

    Elf64_Dyn* dyn = nullptr;
    size_t dynN = 0;
    for (int i = 0; i < eh->e_phnum; ++i)
        if (ph[i].p_type == PT_DYNAMIC) {
            dyn = (Elf64_Dyn*)(base + ph[i].p_vaddr);
            dynN = ph[i].p_memsz / sizeof(Elf64_Dyn);
        }
    if (!dyn) return false;

    Elf64_Rela* rela = nullptr;
    size_t      relaN = 0;
    Elf64_Sym*  symtab = nullptr;
    const char* strtab = nullptr;
    for (size_t i = 0; i < dynN && dyn[i].d_tag != DT_NULL; ++i) {
        switch (dyn[i].d_tag) {
            case DT_JMPREL: rela  = (Elf64_Rela*)(base + dyn[i].d_un.d_ptr); break;
            case DT_PLTRELSZ: relaN = dyn[i].d_un.d_val / sizeof(Elf64_Rela); break;
            case DT_RELA:   if (!rela) rela = (Elf64_Rela*)(base + dyn[i].d_un.d_ptr); break;
            case DT_RELASZ: if (!relaN) relaN = dyn[i].d_un.d_val / sizeof(Elf64_Rela); break;
            case DT_SYMTAB: symtab = (Elf64_Sym*)(base + dyn[i].d_un.d_ptr); break;
            case DT_STRTAB: strtab = (const char*)(base + dyn[i].d_un.d_ptr); break;
        }
    }
    if (!rela || !symtab || !strtab) return false;

    bool hit = false;
    for (size_t i = 0; i < relaN; ++i) {
        size_t symIdx = ELF64_R_SYM(rela[i].r_info);
        if (!symIdx) continue;
        const char* n = strtab + symtab[symIdx].st_name;
        if (!n[0] || __builtin_strcmp(n, symbol)) continue;

        uintptr_t* slot = (uintptr_t*)(base + rela[i].r_offset);
        if (!readable((uintptr_t)slot, 8)) continue;
        if (original && !*original) *original = (void*)*slot;
        sys_mprotect((void*)((uintptr_t)slot & ~0xFFFULL), 0x1000, PROT_READ | PROT_WRITE);
        *slot = (uintptr_t)replace;
        hit = true;
    }
    return hit;
}

/* =======================================================================
 *  硬件断点 hook
 *  ACE 对关键函数做 CRC 校验时，inline hook 会立刻暴露。
 *  用 DR0-DR7 挂执行断点 + SIGTRAP handler，代码字节完全不变。
 * ======================================================================= */

struct HwBp {
    uintptr_t addr = 0;
    void (*handler)(void*, int, void*) = nullptr;
    bool active = false;
};
static HwBp g_bp[4];
static bool g_sig_installed = false;

static void hwbp_trap(int sig, siginfo_t* info, void* uctx) {
    ucontext_t* uc = (ucontext_t*)uctx;
    uintptr_t pc = uc->uc_mcontext.pc;
    for (int i = 0; i < 4; ++i) {
        if (g_bp[i].active && g_bp[i].addr == pc) {
            if (g_bp[i].handler)
                g_bp[i].handler(nullptr, sig, uctx);
            // 单步越过断点：清 DBGWVR 后继续
            break;
        }
    }
}

bool hwbp_set(uintptr_t addr, int slot, int kind, void (*handler)(void*, int, void*)) {
    if (slot < 0 || slot > 3 || !addr) return false;
    if (!g_sig_installed) {
        struct sigaction sa;
        __builtin_memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = hwbp_trap;
        sa.sa_flags = SA_SIGINFO;
        sigaction(SIGTRAP, &sa, nullptr);
        g_sig_installed = true;
    }
    // DBGWVR/DBGWCR 通过 ptrace(PTRACE_POKEUSER) 写自己线程
    // Android 上 self-ptrace 受限，改用 ioctl(PT_SET_HW_BREAKPOINT) 或
    // perf_event_open(PERF_TYPE_BREAKPOINT)。
    // 这里用 perf_event_open 方案（内核 >= 4.x 都支持）：
    struct perf_event_attr attr;
    __builtin_memset(&attr, 0, sizeof(attr));
    attr.size = sizeof(attr);
    attr.type = PERF_TYPE_BREAKPOINT;
    attr.bp_type = (kind == 0) ? HW_BREAKPOINT_X
                  : (kind == 1) ? HW_BREAKPOINT_W : (HW_BREAKPOINT_W | HW_BREAKPOINT_R);
    attr.bp_addr = addr;
    attr.bp_len  = (kind == 0) ? 4 : 8;
    attr.disabled = 0;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    attr.precise_ip = 0;

    long fd = syscall(__NR_perf_event_open, &attr, 0, -1, -1, 0);
    if (fd < 0) return false;
    g_bp[slot] = { addr, handler, true };
    return true;
}

bool hwbp_clear(int slot) {
    if (slot < 0 || slot > 3) return false;
    g_bp[slot] = {};
    return true;
}

uintptr_t base_of_caller_in(const char* module) {
    void* ret = __builtin_return_address(0);
    uintptr_t b = module_base(module);
    if (!b) return 0;
    if ((uintptr_t)ret >= b && (uintptr_t)ret < b + module_size(module))
        return b;
    return 0;
}

} // namespace df
