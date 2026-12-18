# loader — 免 root 注入方案

## 一键注入（推荐入口）

```bash
# Windows
inject.bat 三角洲.apk --install

# Linux / macOS / WSL
./inject.sh 三角洲.apk --install
```

一条命令完成：**编译模块（没有 so 时）→ ELF DT_NEEDED 注入 →
APK 重打包（STORED + 4096 对齐，自实现 zipalign）→ 清旧签名 →
apksigner v1+v2+v3 重签 → adb install**。

底层是 `tools/onekey.py` + `tools/elf_inject.py`，不依赖
patchelf / lief / apktool / zipalign，只需要 Python 3.8+ 和
Android build-tools 里的 `apksigner`（签名绕不开）。

常用参数：

```bash
python tools/onekey.py df.apk --so out/libdfmod.so --install
python tools/onekey.py df.apk --lib libUE4.so --out patched.apk
python tools/onekey.py df.apk --no-sign          # 只出未签名包
```

`elf_inject.py` 的注入原理（为什么不用 patchelf）：
把整个 `Elf64_Dyn` 数组搬到最后一个 PT_LOAD 段末尾的文件 padding
里（扩大该段的 `p_filesz`/`p_memsz` 把 padding 纳入映射），在原
`DT_NULL` 位置插入新 `DT_NEEDED`，末尾补 `DT_NULL`，再把
`PT_DYNAMIC` 的 `p_offset/p_vaddr` 指向新数组。新字符串写在数组
后面，`d_val = 字符串vaddr - DT_STRTAB vaddr`。找不到 padding 时
退化成"原地覆盖一个独占的 DT_NEEDED 字符串"。

---

## 方案 A：重打包注入（上面一键脚本做的事）

把 `libdfmod.so` 塞进游戏 APK，并让它在 `libUE4.so` 之前加载：

```bash
bash loader/repack.sh <游戏apk> out-dfmod.apk
adb install -r out-dfmod.apk
```

`repack.sh` 做四件事：

1. `apktool d` 解包
2. 把 `libdfmod.so` 放进 `lib/arm64-v8a/`
3. 在 `libUE4.so` 的 `DT_NEEDED` 里加一项 `libdfmod.so`（用
   `patchelf --add-needed` 或直接改 `.dynamic`），系统加载器会按
   依赖顺序先加载我们的 so，`JNI_OnLoad` 在游戏任何代码之前执行
4. 重打包 + zipalign

签名问题：重打包后签名必然变化，游戏会校验。两个处理方式：

- **签名校验 patch**：ACE 的包名校验在 `libmsf.so` / `SGSecurity` 里，
  用 `tools/OFFSETS.md` 的方法定位 `getSignature` 调用点，把比较结果
  patch 成常量（`dfmod` 的 `anticheat_patch()` 已含扫描逻辑，把
  `kAntiCheatNames` 加上 `msf` 即可覆盖）
- **保留原签名**：用 `apksigner sign --ks 原签名`（如果你有渠道签名）

## 方案 B：虚拟容器（免 root 多开框架）

用 VirtualApp 系容器（太极 / 太极·免Root / VirtualXposed 类）：

1. 容器 App 内置 `libdfmod.so`
2. 容器启动游戏前，在 `InstalledApk.get()` 阶段把 `libdfmod.so` 加进
   `ApplicationInfo.nativeLibraryDir`，并 hook `System.loadLibrary`
   让 `libUE4.so` 加载时先 `dlopen("libdfmod.so")`
3. 游戏跑在容器进程里，我们的 so 在同一进程，内存读写直接进行

容器路线的检测点（`antidetect.cpp` 已覆盖）：

| 检测 | 绕过 |
|------|------|
| `/proc/self/cgroup` 里的容器包名 | `maps_filter_install` 后 cgroup 读取走 SVC，内容过滤 |
| `data/data/<容器包>` 路径 | `env_scrub` 抹路径字符串 |
| `getRunningAppProcesses` | 容器层 hook，返回游戏包名 |
| 多开特征文件（`.vapp` 等） | `getdents64` 过滤 |

## 方案 C：Shizuku / 无线调试（Android 11+，免 root 免容器）

`adb shell settings put global hidden_api_policy 1` 后用
`pm grant` 拿 `PACKAGE_USAGE_STATS`，配合 `app_process` 启动的
服务进程做注入。这条路线 ACE 检测较弱，但需要每次开机重连。

## 文件检测的完整绕过链

```
加载前:  so 文件放在 app 私有目录，随机名（8 字节随机 + .so）
加载时:  dlopen 后立即 unlink（env_scrub），磁盘上不再存在
加载后:  solist_unlink_self() 从 linker 链表摘除
         scrub_self_strings() 抹掉 DT_SONAME
         maps 过滤让 /proc/self/maps 看不到
代码段:  shadow.cpp 对 libUE4.so 的 fd 读请求返回原始干净内容
         （ACE 校验文件哈希时拿到的是未 hook 版本）
```

## 首次运行检查

```bash
adb logcat -s dfmod
# 期望输出：
#   dfmod: JNI_OnLoad, tid=xxxx
#   dfmod/ad: antidetect ready
#   dfmod/ue: libUE4.so at 7xxxxxxxxx
#   dfmod/ue: offsets resolved
#   dfmod: dfmod ready (backend=1)
```

如果 `offsets FAILED`：按 `tools/OFFSETS.md` 填 `df_config.h`。
