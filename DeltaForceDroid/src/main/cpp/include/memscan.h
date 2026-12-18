#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <initializer_list>

namespace df {

struct MapRange {
    uintptr_t start;
    uintptr_t end;
    int       prot;
    char      name[256];
};

/* 用 SVC 读 /proc/self/maps，不经过被 ACE hook 的 libc open/read */
bool        maps_load();
size_t      maps_count();
const MapRange* maps_data();

/* 按模块名（子串匹配）拿基址，例如 "libUE4.so" */
uintptr_t   module_base(const char* name);
size_t      module_size(const char* name);
uintptr_t   module_end(const char* name);
const char* module_path(const char* name);

/* 地址可读性判定（基于 maps 缓存，不触发 SIGSEGV） */
bool        readable(uintptr_t addr, size_t len);
bool        writable(uintptr_t addr, size_t len);
bool        executable(uintptr_t addr, size_t len);

template <typename T>
bool mem_read(uintptr_t addr, T& out) {
    if (!addr || !readable(addr, sizeof(T))) return false;
    __builtin_memcpy(&out, reinterpret_cast<const void*>(addr), sizeof(T));
    return true;
}
template <typename T>
bool mem_write(uintptr_t addr, const T& val) {
    if (!addr || !writable(addr, sizeof(T))) return false;
    __builtin_memcpy(reinterpret_cast<void*>(addr), &val, sizeof(T));
    return true;
}
uintptr_t read_ptr(uintptr_t addr);
float     read_f32(uintptr_t addr);
int32_t   read_i32(uintptr_t addr);
uint8_t   read_u8(uintptr_t addr);
bool      read_buf(uintptr_t addr, void* dst, size_t len);
bool      write_buf(uintptr_t addr, const void* src, size_t len);
void      read_cstr(uintptr_t addr, char* out, size_t cap);

/* 指针链：p = base; p = *(p+o1); p = *(p+o2) ... */
uintptr_t follow(uintptr_t base, std::initializer_list<uint64_t> chain);

/* 特征码扫描。pattern 形如 "48 8B 05 ?? ?? ?? ?? E8"，?? 为通配 */
uintptr_t scan_aob(const char* pattern, uintptr_t start, size_t size);
uintptr_t scan_aob_module(const char* pattern, const char* module, int prot = 5 /*R|X*/);
uintptr_t scan_aob_pattern_module(const char* pattern, const char* module);

/* 把某条 ADRP+ADD / ADRP+LDR 指令对里算出的目标地址解出来 */
uintptr_t resolve_adrp_pair(uintptr_t insn_addr);

} // namespace df
