#pragma once
#include <cstdint>
#include <cstddef>

namespace df {

/* 反检测层总入口：在 JNI_OnLoad 里最先调用 */
void antidetect_init();

/* maps 过滤：把 kHideNames 里的模块行从 /proc/self/maps 读出结果里剔除，
 * 并对 libUE4.so 的 r-x 段做影子回读（代码 CRC 校验返回原始字节） */
void maps_filter_install();

/* libc 关键函数 GOT hook：openat/stat/faccessat/getdents64/read/pread64
 *  - kHiddenPaths -> ENOENT
 *  - 自身 so 路径 -> ENOENT
 *  - libUE4.so fd -> 影子内容 */
void file_hooks_install();

/* 属性伪造：__system_property_get 系列 */
void prop_hooks_install();

/* ptrace 假象：PTRACE_TRACEME 返回 0 但不留痕；PTRACE_ATTACH 返回 EPERM */
void ptrace_fake_install();

/* 信号吞掉：对自身线程发 SIGABRT/SIGSEGV 的 kill/tgkill 返回成功但不投递 */
void signal_swallow_install();

/* dlopen 拦截：ACE 运行期 dlopen 检测模块（如 tersafe）时返回失败 */
void dlopen_block_install();

/* ACE 扫描线程短路：定位 tersafe/ACE 的扫描函数入口，直接 patch 成 ret */
void anticheat_patch();

/* /proc/self/task 目录隐藏：getdents64 过滤我们的线程 */
void task_hide_install();

/* 环境清理：unlink 自身 so 文件、清 linker 环境变量、抹 soname */
void env_scrub();

/* 检测是否已经初始化 */
bool antidetect_ready();

} // namespace df
