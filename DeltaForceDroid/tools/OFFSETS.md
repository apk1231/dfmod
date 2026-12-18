# OFFSETS.md — 偏移与特征码确认流程

模块加载后所有偏移都从 `df_config.h` 的 `Offsets` 结构取；这里记录
每个版本怎么确认，以及兜底的模式扫描。

## 1. 确认包名与主模块

```bash
adb shell pm list packages | grep -Ei 'delta|proxima|dfc'
adb shell pidof <包名>
adb shell cat /proc/<pid>/maps | grep -E '\.so' | awk '{print $6}' | sort -u
```

三角洲行动安卓端主模块是 `libUE4.so`（UE4 定制分支，arm64）。
改 `DF_PKG` / `DF_MAIN_SO` 宏即可适配渠道包。

## 2. GWorld / GNames / GObjects

首选：IDA 打开 `libUE4.so`，搜字符串引用：

| 全局 | 定位方法 |
|------|----------|
| `GWorld` | 搜 `"WorldContextObject"`，取其 ADRP+LDR 引用；或 `UGameEngine::Tick` 里第一个 STR 到 .data 的指针 |
| `GNames` | 搜 `"/Script/CoreUObject"`，FNamePool 初始化函数的 ADRP 目标 |
| `GObjects` | `FUObjectArray::FUObjectArray` 构造函数的 `this` 来源 |

兜底（代码已实现）：`ue.cpp::resolve_globals()` 扫 libUE4.so 的 RW 段，
按 `指针 -> +OwningGameInstance -> LocalPlayers[0] -> PlayerController`
的链形验证候选 GWorld，命中即写入 `g_off.GWorld`。

## 3. 常用结构偏移

用 CE（GameGuardian）在内存里跟：

```
GWorld                          -> UWorld*
UWorld   +0x38  = Level         -> ULevel*
ULevel   +0xA0  = Actors(TArray: ptr+num)
AActor   +0x130 = RootComponent -> USceneComponent*
AActor   +0x2D8 = Mesh          -> USkeletalMeshComponent*
USceneComponent +0x1B0 = RelativeLocation (FVector)
APlayerController +0x1B0 = ControlRotation (FRotator)
APlayerCameraManager +0x210 = POV (FMinimalViewInfo)
```

验证方法：进训练场，开 GG 搜自己坐标（float，3 连），找到 RootComponent
位置；再从 Actor 头开始做偏移差。

## 4. 骨骼

`USkeletalMeshComponent` 里 `ComponentSpaceTransforms`（TArray<FTransform>）。
FTransform 布局：`FQuat(0x10) + FVector Translation(0x10) + pad(0x4) + FVector Scale(0x10) + pad(0x4)` = 0x60/骨骼。

标准人形索引（UE4 Mannequin）：
```
0  pelvis_01      4  spine_04(颈根)
1  spine_01       6  head_01
2  spine_02      21/22 shoulder_l/r
3  spine_03      35/36 hand_l/r
62/63 foot_l/r
```
`ue.cpp::read_bones()` 里的 `map[]` 按目标版本骨骼名微调。

## 5. 反检测相关

ACE 模块名：`tersafe` / `tersafe2` / `libtp2`（腾讯 ACE）。
定位扫描函数：搜 `"/proc/self/maps"` 字符串的 ADRP 引用，回溯函数头
（`antidetect.cpp::anticheat_patch()` 已实现自动 patch 成 RET）。

## 6. 版本更新流程

1. 旧 so 与新 so 做 bindiff（Diaphora / bindiff 插件），导出函数偏移迁移
2. 跑 `ue_resolve_offsets()` 的兜底扫描，看 GWorld 是否自动命中
3. 训练场验证：ESP 出框 -> 骨骼 -> 自瞄 -> 压枪，逐级开
