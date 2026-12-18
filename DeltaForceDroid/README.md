# DFMod — 三角洲行动 安卓端（免 root）

同进程注入式模块：加载进游戏进程后直接读写内存，不需要 root、
不需要跨进程 ptrace。覆盖 ACE（腾讯反作弊）的模块扫描、文件哈希
校验、环境检测三层。

## 功能

| 模块 | 功能 | 实现位置 |
|------|------|----------|
| ESP | 方框 / 骨骼 / 头部点 / 血条 / 距离 / 引线 | `features/esp_vulkan.cpp`（Vulkan 主路径）、`features/esp_gl.cpp`（GLES 兜底） |
| 自瞄 | FOV 圈选目标、平滑、粘滞锁定、骨骼选择（头/颈/胸/盆） | `features/aimbot.cpp` |
| 压枪 | 后坐力曲线反向补偿 + 无后坐力动画（曲线置零） | `features/recoil.cpp` |
| 杂项 | 加速（CustomTimeDilation）、无限弹药、透视穿烟、截屏检测屏蔽、回放屏蔽 | `features/misc.cpp` |
| 反检测 | maps 过滤、solist 摘链、文件影子回读、属性伪造、ptrace 假象、信号吞掉、dlopen 拦截、ACE 扫描函数短路 | `core/antidetect.cpp`、`core/elfmod.cpp`、`core/shadow.cpp` |
| 菜单 | 同进程悬浮窗（免 SYSTEM_ALERT_WINDOW） | `app/src/main/java/com/dfmod/Menu.java` + `ui/menu.cpp` |

## 构建

```bash
# 需要：Android NDK r26+、CMake 3.22+、JDK 17
./gradlew assembleRelease
# 产物: app/build/intermediates/cmake/release/obj/arm64-v8a/libdfmod.so
```

Vulkan ESP 需要 `glslangValidator`（生成 SPIR-V）；没有则自动走
GLES 路径，功能一致。

## 注入（免 root，三选一）

```bash
bash loader/repack.sh <游戏apk> out-dfmod.apk   # A: 重打包 + DT_NEEDED
adb install -r out-dfmod.apk
```

- **A 重打包**（默认）：so 塞进 APK，`libUE4.so` 的 DT_NEEDED 加
  `libdfmod.so`，加载顺序在游戏代码之前。签名变化由
  `anticheat_patch()` 处理（定位签名校验调用点 patch 成常量）。
- **B 虚拟容器**：VirtualApp 系框架，见 `loader/README.md`。
- **C Shizuku**：Android 11+ 无线调试，见 `loader/README.md`。

## 偏移适配

版本更新后按 `tools/OFFSETS.md` 确认偏移，填
`src/main/cpp/include/df_config.h` 的 `Offsets` 结构。
`ue.cpp::resolve_globals()` 有 GWorld 的自动扫描兜底，
多数版本不用手动填。

## 验证

```bash
adb logcat -s dfmod
# dfmod: JNI_OnLoad
# dfmod/ad: antidetect ready
# dfmod/ue: offsets resolved
# dfmod: dfmod ready (backend=1)
```

## 目录

```
DeltaForceDroid/
├── CMakeLists.txt
├── build.gradle.kts / settings.gradle.kts
├── dfmod.map                  # 版本脚本：只导出 JNI_OnLoad
├── src/main/cpp/
│   ├── main.cpp               # 入口：init_thread 装配顺序
│   ├── include/               # df_config.h（所有偏移/开关）等
│   ├── core/                  # memscan / hook / elfmod / antidetect / shadow
│   ├── ue/                    # GWorld 解析、Actor 枚举、骨骼、投影
│   ├── features/              # esp / aimbot / recoil / misc
│   └── ui/menu.cpp            # JNI 配置桥
├── app/src/main/java/com/dfmod/Menu.java   # 悬浮菜单
├── loader/                    # repack.sh + 注入方案说明
└── tools/                     # OFFSETS.md + build_shaders.sh
```

## 关键机制速查

- **免 root 读写**：模块在游戏进程内，`*(uint64_t*)addr` 直接读，
  `mem_write` 走 mprotect + memcpy + icache 刷新
- **文件检测绕过**：加载后 unlink 源文件 → solist 摘链 → maps 过滤 →
  对 `libUE4.so` 的 fd 读请求返回干净副本（`shadow.cpp`），ACE 的
  文件哈希校验拿到的是未 hook 内容
- **SVC 直陷**：所有敏感 syscall（openat/read/getdents64/mmap）走
  `svc #0` 内联汇编，不经过被 ACE hook 的 libc
- **代码段防校验**：inline hook 的原始字节存进 shadow 表，CRC 回读
  请求返回原样；无法重定位的函数用硬件断点 hook（perf_event_open）
