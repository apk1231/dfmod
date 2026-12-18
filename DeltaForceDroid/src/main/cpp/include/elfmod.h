#pragma once
#include <cstdint>
#include <cstddef>

namespace df {

/* ---- 内存中的 ELF 解析（不落盘、不依赖 dl_iterate_phdr）---- */
struct ElfSeg {
    uintptr_t vaddr;      // 已加基址
    size_t    memsz;
    size_t    filesz;
    int       prot;
};

bool        elf_parse(const char* module, void* out);   // 保留给内部使用
uintptr_t   elf_dynsym_lookup(const char* module, const char* sym);

/* ---- 把自身 soinfo 从 linker 的 solist 双向链表里摘掉 ----
 *  Android 10-15 的 soinfo 布局不同，这里按特征定位 next/prev 字段偏移，
 *  摘链后 /proc/self/maps 与 dl_iterate_phdr 都不再列出我们的 so。
 */
bool        solist_unlink_self();

/* ---- 从 linker 的 soinfo 链表里遍历模块（拿到真实加载基址，绕过 maps 过滤）---- */
struct SoInfoView { uintptr_t base; const char* name; uintptr_t size; };
bool        solist_walk(bool (*cb)(const SoInfoView&, void*), void* ud);

/* ---- 抹掉自身在 .dynamic 里留下的 soname / 路径字符串 ---- */
void        scrub_self_strings();

} // namespace df
