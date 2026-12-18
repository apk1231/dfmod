# DFMod 注入器 App

手机上直接完成注入的成品应用。不需要 PC、不需要 root、不需要 adb。

```
选 APK（系统文件管理器）→ 注入 libdfmod.so → 重打包对齐 → v2 签名 → 安装
```

## 构建

前提：`DeltaForceDroid/out/libdfmod.so` 已存在（先跑 `bash tools/build.sh`）。

```bash
# 方式 1：Android Studio 打开 InjectorApp/ 直接 Run
# 方式 2：命令行
cd InjectorApp && ./gradlew assembleRelease
# 或从模块工程一键出成品：
bash ../DeltaForceDroid/tools/package.sh
```

`app/build.gradle.kts` 里把 `../DeltaForceDroid/out` 挂成了 assets 目录，
所以 `libdfmod.so` 会自动打进 APK，不用手动拷。

## 界面流程

| 按钮 | 动作 |
|---|---|
| ① 选择 APK 文件 | `ACTION_OPEN_DOCUMENT`，系统文件管理器挑 apk |
| ① 选择目录 | `ACTION_OPEN_DOCUMENT_TREE`，列出目录下所有 apk 供选 |
| ② 替换 libdfmod.so | 可选，从文件管理器挑一个新编出来的 so 覆盖内置 |
| ③ 开始注入 | 执行全流程，日志区实时输出 |
| ④ 安装成品 | PackageInstaller 会话，拉起系统安装确认 |

也支持从文件管理器"分享到 DFMod 注入器"直接带 APK 进来
（Manifest 注册了 `ACTION_VIEW` / `ACTION_SEND` + apk MIME）。

## 注入器内部做了什么

1. **找主模块**：`lib/arm64-v8a/` 下按 `libUE4.so > libunity.so >
   libil2cpp.so > libmain.so` 优先，都没有就取体积最大的 so。
2. **ELF 注入**（`ElfInjector.java`）：把 `libUE4.so` 解到临时文件，
   流式解析 ELF header + program header + `.dynamic`，用
   PT_DYNAMIC 搬移法加一条 `DT_NEEDED = libdfmod.so`，全程不把
   几百 MB 的 so 读进内存。
3. **重打包**（`ZipAlignWriter.java`）：自写 ZIP 写入器，所有
   `lib/arm64-v8a/*.so` 强制 STORED + 4096 对齐（extra field
   `0xD993`），剔除旧 `META-INF` 签名。
4. **v2 签名**（`ApkSignerV2.java` + `MiniCert.java`）：生成
   RSA-2048 密钥对，手写 DER 自签 X.509，按 APK Signature Scheme
   v2 规范构造签名块（chunked SHA-256 内容摘要 + signer 结构），
   插在中央目录前并回填 EOCD 偏移。
5. **终检**：从成品里再解一次主 so，确认 `DT_NEEDED` 含
   `libdfmod.so`、所有 so 都是 STORED，才允许安装。

## 权限

只需要 `REQUEST_INSTALL_PACKAGES`（Android 8+ 要用户在设置里开
"安装未知应用"，App 会自动跳过去）。SAF 选文件不需要存储权限。

## 已知边界

- 只处理 arm64（三角洲行动安卓端只有 64 位包）
- 目标 APK 若对 `libUE4.so` 做文件哈希自校验，DT_NEEDED 改完会起不来：
  改用 `DeltaForceDroid/loader/Injector.java` 的 appComponentFactory
  路线（不动 so 字节）
- 只做 v2 签名。minSdk 26 的机器上 v2 足够；个别 ROM 要求 v3 时
  走 `installViaIntent` 兜底
