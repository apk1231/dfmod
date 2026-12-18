#include "elfmod.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <sys/mman.h>

#define LOGT(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/elf", __VA_ARGS__)

/* =======================================================================
 *  bionic linker 的 soinfo 链表操作。
 *
 *  不同 Android 版本 soinfo 字段偏移不同，这里不硬编码：
 *    1) dlopen(liblog.so, RTLD_NOLOAD) 拿到一个已知 soinfo 指针
 *    2) 扫描出 next 字段偏移（能走通长链的偏移即为 next）
 *    3) 用 node->next->prev == node 反推 prev 字段偏移
 *    4) 在每个节点里扫描等于自身 maps 基址的字段 -> base 偏移
 *    5) 摘链；再对"第二条链"（dl_iterate_phdr 用的 link_map 链）做同样处理
 * ======================================================================= */

namespace df {
namespace {

constexpr size_t kNodeScan = 0x300;   // soinfo 前 0x300 字节内找字段
constexpr int    kMaxNodes = 512;

struct Chain {
    size_t nextOff = 0;
    size_t prevOff = 0;
    size_t baseOff = 0;
    size_t nameOff = 0;
    uintptr_t head = 0;
    bool   valid = false;
};

Chain g_chain;

uintptr_t self_base_ = 0;
char      self_tag_[64] = "dfmod";

bool looks_like_node(uintptr_t p) {
    if (p < 0x1000) return false;
    // 节点头两个字段是 magic/flags，通常是较小的整数
    uint64_t a = 0, b = 0;
    if (!mem_read(p, a) || !mem_read(p + 8, b)) return false;
    if (a == 0 || a > 0x10000000ULL) return false;
    return true;
}

bool is_cstr(uintptr_t p, const char* expectSub, char* out, size_t cap) {
    if (!readable(p, 4)) return false;
    const char* s = (const char*)p;
    if (s[0] < 0x20 || s[0] == 0x7f) return false;
    size_t i = 0;
    for (; i < cap - 1 && readable(p + i, 1) && s[i]; ++i) out[i] = s[i];
    out[i] = 0;
    if (i == 0) return false;
    if (!expectSub) return true;
    return __builtin_strstr(out, expectSub) != nullptr;
}

// 找出 next 偏移：从已知节点出发，某个偏移能连续跳 >8 步且每步都像节点
size_t discover_next_off(uintptr_t start) {
    for (size_t off = 0x08; off <= 0x40; off += 8) {
        uintptr_t cur = start;
        int steps = 0;
        bool ok = true;
        for (; steps < 64; ++steps) {
            uintptr_t nx = 0;
            if (!mem_read(cur + off, nx) || !nx || !looks_like_node(nx)) { ok = false; break; }
            if (nx == start) break;      // 成环，说明是链表
            cur = nx;
        }
        if (ok && steps >= 8) return off;
    }
    return 0;
}

// 反推 prev：node->next->prev == node
size_t discover_prev_off(uintptr_t start, size_t nextOff) {
    uintptr_t a = start;
    uintptr_t b = 0;
    if (!mem_read(a + nextOff, b) || !b) return 0;
    for (size_t off = 0x08; off <= 0x60; off += 8) {
        if (off == nextOff) continue;
        uintptr_t back = 0;
        if (mem_read(b + off, back) && back == a) return off;
    }
    return 0;
}

// 在节点里找 base（值等于该模块 maps 首段基址）与 name（指向含 ".so"/"lib" 的字符串）
bool profile_node(uintptr_t node, size_t nextOff, uintptr_t* base, char* name, size_t cap,
                  size_t* baseOff, size_t* nameOff) {
    if (base) *base = 0;
    if (name) name[0] = 0;
    if (baseOff) *baseOff = 0;
    if (nameOff) *nameOff = 0;

    char tmp[128];
    for (size_t off = 0x10; off < kNodeScan; off += 8) {
        if (off == nextOff) continue;
        uintptr_t v = 0;
        if (!mem_read(node + off, v)) continue;
        if (!baseOff && !*baseOff) {
            uintptr_t mb = 0;
            // v 落在某个已映射模块的起始地址上 -> 认定是 base
            for (size_t i = 0; i < maps_count(); ++i) {
                if (maps_data()[i].name[0] && maps_data()[i].start == v) { mb = v; break; }
            }
            if (mb) { if (base) *base = mb; if (baseOff) *baseOff = off; }
        }
        if (!nameOff || !*nameOff) {
            if (is_cstr(v, ".so", tmp, sizeof(tmp)) || is_cstr(v, "lib", tmp, sizeof(tmp))) {
                // 排除路径型字符串（含 '/' 的是 full path，也可用）
                if (name) __builtin_strncpy(name, tmp, cap - 1);
                if (nameOff) *nameOff = off;
            }
        }
        if ((base && *base) || (nameOff && *nameOff)) { /* 继续找另一个 */ }
    }
    return true;
}

bool build_chain() {
    if (g_chain.valid) return true;

    void* h = dlopen("liblog.so", RTLD_NOLOAD | RTLD_NOW);
    if (!h) h = dlopen("libc.so", RTLD_NOLOAD | RTLD_NOW);
    if (!h) return false;

    uintptr_t node = (uintptr_t)h;
    size_t nx = discover_next_off(node);
    if (!nx) return false;
    size_t pv = discover_prev_off(node, nx);

    g_chain.nextOff = nx;
    g_chain.prevOff = pv;
    g_chain.head = node;
    g_chain.valid = true;
    LOGT("soinfo chain: next=+0x%zx prev=+0x%zx head=%lx",
         nx, pv, (unsigned long)node);
    return true;
}

} // namespace

bool solist_walk(bool (*cb)(const SoInfoView&, void*), void* ud) {
    if (!build_chain()) return false;
    uintptr_t cur = g_chain.head;
    char name[128];
    for (int i = 0; i < kMaxNodes && cur; ++i) {
        uintptr_t next = 0;
        if (!mem_read(cur + g_chain.nextOff, next)) break;

        SoInfoView v{};
        profile_node(cur, g_chain.nextOff, &v.base, name, sizeof(name), nullptr, nullptr);
        v.name = name;
        if (!v.base) v.name = "";
        if (!cb(v, ud)) return true;
        cur = next;
    }
    return true;
}

/* ---- 把自身节点从链表摘掉 ---- */
bool solist_unlink_self() {
    if (!build_chain()) return false;
    if (!self_base_) self_base_ = module_base("dfmod");
    if (!self_base_) return false;

    uintptr_t cur = g_chain.head;
    for (int i = 0; i < kMaxNodes && cur; ++i) {
        uintptr_t base = 0;
        char nm[128];
        size_t bo = 0, no = 0;
        profile_node(cur, g_chain.nextOff, &base, nm, sizeof(nm), &bo, &no);

        if (base == self_base_ || __builtin_strstr(nm, self_tag_)) {
            uintptr_t nxt = 0, prv = 0;
            mem_read(cur + g_chain.nextOff, nxt);
            if (g_chain.prevOff) mem_read(cur + g_chain.prevOff, prv);

            if (nxt) sys_mprotect((void*)(nxt & ~0xFFFULL), 0x1000, PROT_READ | PROT_WRITE);
            if (prv) sys_mprotect((void*)(prv & ~0xFFFULL), 0x1000, PROT_READ | PROT_WRITE);

            // prev->next = self->next
            if (prv && g_chain.nextOff)
                __builtin_memcpy((void*)(prv + g_chain.nextOff), &nxt, 8);
            // next->prev = self->prev
            if (nxt && g_chain.prevOff)
                __builtin_memcpy((void*)(nxt + g_chain.prevOff), &prv, 8);

            LOGT("solist: unlinked self at %lx (base %lx)",
                 (unsigned long)cur, (unsigned long)base);
            return true;
        }
        uintptr_t next = 0;
        if (!mem_read(cur + g_chain.nextOff, next) || next == cur) break;
        cur = next;
    }
    return false;
}

void set_self_tag(const char* tag, uintptr_t base) {
    __builtin_strncpy(self_tag_, tag, sizeof(self_tag_) - 1);
    self_base_ = base;
}

/* ---- 清掉自身 ELF 里的 soname / 路径字符串 ---- */
void scrub_self_strings() {
    uintptr_t base = self_base_ ? self_base_ : module_base("dfmod");
    if (!base) return;
    Elf64_Ehdr* eh = (Elf64_Ehdr*)base;
    if (!readable((uintptr_t)eh, sizeof(*eh))) return;
    Elf64_Phdr* ph = (Elf64_Phdr*)(base + eh->e_phoff);

    Elf64_Dyn* dyn = nullptr;
    size_t dynN = 0;
    for (int i = 0; i < eh->e_phnum; ++i)
        if (ph[i].p_type == PT_DYNAMIC) {
            dyn = (Elf64_Dyn*)(base + ph[i].p_vaddr);
            dynN = ph[i].p_memsz / sizeof(Elf64_Dyn);
        }
    if (!dyn) return;

    const char* strtab = nullptr;
    uintptr_t soname = 0;
    for (size_t i = 0; i < dynN && dyn[i].d_tag != DT_NULL; ++i) {
        if (dyn[i].d_tag == DT_STRTAB) strtab = (const char*)(base + dyn[i].d_un.d_ptr);
        if (dyn[i].d_tag == DT_SONAME) soname = dyn[i].d_un.d_val;
    }
    if (strtab && soname) {
        char* s = (char*)(strtab + soname);
        size_t len = 0;
        while (readable((uintptr_t)(s + len), 1) && s[len]) ++len;
        sys_mprotect((void*)((uintptr_t)s & ~0xFFFULL), 0x1000, PROT_READ | PROT_WRITE);
        for (size_t i = 0; i < len; ++i) s[i] = 'x';   // 长度保持，内容打码
    }
}

/* ---- 在指定模块的 .dynsym 里查导出符号 ---- */
uintptr_t elf_dynsym_lookup(const char* module, const char* sym) {
    return sym_in_module(module, sym);
}

} // namespace df
