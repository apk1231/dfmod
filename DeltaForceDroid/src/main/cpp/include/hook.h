#pragma once
#include <cstdint>
#include <cstddef>

namespace df {

/* ---- 内联 hook（ARM64）----
 * 目标前 16 字节改写为:
 *   LDR X16, #8
 *   BR  X16
 *   .quad dst
 * 原指令搬到 trampoline 并做 PC 相关内容重定位后跳回。
 */
bool  hook_install(uintptr_t target, void* replace, void** trampoline);
bool  hook_install_named(uintptr_t target, void* replace, void** trampoline, const char* tag);
bool  hook_remove(uintptr_t target);
void  hook_patch_jump(uintptr_t target, uintptr_t dst);   // 纯跳转，不保留原逻辑

/* ---- GOT/PLT hook：把某个模块导入表里的函数指针换掉 ---- */
bool  got_hook(const char* module, const char* symbol, void* replace, void** original);

/* ---- 硬件断点 hook（DR0-DR7）----
 * 不进 r-x 段、不改代码字节，用于 ACE 会做 CRC 校验的函数。
 * 单线程模式：用 ptrace 在自己线程上挂执行断点，命中后走 SIGTRAP。
 */
bool  hwbp_set(uintptr_t addr, int slot, int kind /*0=exec 1=write 2=rw*/,
               void (*handler)(void* ctx, int sig, void* ucontext));
bool  hwbp_clear(int slot);

/* ---- 导出符号解析 ---- */
uintptr_t sym_in_module(const char* module, const char* symbol);
uintptr_t base_of_caller_in(const char* module);

} // namespace df
