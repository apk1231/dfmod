#pragma once
#include <cstdint>
#include <cstddef>
#include <sys/types.h>

namespace df {

/* 保存被 inline hook 覆盖的原始字节，供 ACE 做代码 CRC 校验时回读原样 */
struct ShadowEntry {
    uintptr_t addr;
    uint8_t   orig[16];
    size_t    len;
};

void  shadow_record(uintptr_t addr, const void* orig, size_t len);
bool  shadow_lookup(uintptr_t addr, size_t len, void* out);

/* 为某个 fd 建立"干净影子"：ACE 用 read/pread64 校验 libUE4.so 文件哈希时，
 * 我们从原始 APK/APK 内 so 读出未修改内容返回，而内存里是已 hook 版本。 */
bool  shadow_bind_fd(int fd, const char* cleanPath, size_t size);
bool  shadow_serve(int fd, void* buf, size_t count, long offset, ssize_t* out);
bool  shadow_is_bound(int fd);

/* 记录我们自己的 so 在内存里被改过的位置，用于 hook_remove */
void  shadow_dump();

} // namespace df
