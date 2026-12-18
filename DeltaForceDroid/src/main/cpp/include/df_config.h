#pragma once
#include <cstdint>
#include <cstddef>

/* =======================================================================
 *  目标环境。包名 / so 名 / 偏移随版本变化，用 tools/OFFSETS.md 的流程确认
 *  后填这里，其余代码全部从这里取，不散落硬编码。
 * ======================================================================= */

#ifndef DF_PKG
#define DF_PKG "com.proxima.dfc"          // adb shell pm list packages | grep -Ei 'delta|proxima|dfc'
#endif
#ifndef DF_MAIN_SO
#define DF_MAIN_SO "libUE4.so"            // 三角洲行动 UE4 移动端主模块
#endif
#ifndef DF_VULKAN_ICD
#define DF_VULKAN_ICD "libvulkan.so"
#endif

namespace df {

/* ---- 需要隐藏的模块名片段（maps / solist / dladdr 全部过滤） ---- */
static constexpr const char* kHideNames[] = {
    "dfmod", "libglue", "libstagefright", "libfrida", "frida-gadget",
    "libsubstrate", "libxposed", "lspd", "libriru", "zygisk", "libdae",
};

/* ---- ACE / 常见反作弊模块名片段（用于定位并 patch 其扫描线程） ---- */
static constexpr const char* kAntiCheatNames[] = {
    "tersafe", "tersafe2", "ace", "ace-guard", "gameguardian", "bogus",
    "dpt", "shamiko", "gsan", "tp2", "xtrap", "msf", "gcloud", "beakfly",
    "safepay", "apdid", "libgamemaster", "libtp2",
};

/* ---- 文件检测：这些路径一律对 ACE 返回 ENOENT ---- */
static constexpr const char* kHiddenPaths[] = {
    "/system/bin/su", "/system/xbin/su", "/sbin/su", "/su/bin/su",
    "/system/app/Superuser.apk", "/system/app/Magisk.apk", "/data/adb/magisk",
    "/data/adb/modules", "/data/adb/zygisk", "/data/adb/riru",
    "/data/local/tmp/frida", "/data/local/tmp/re.frida.server",
    "/dev/.magisk", "/debug_ramdisk", "/data/adb/service.d",
    "/sdcard/Android/obb/" DF_PKG "/dfmod", "/data/data/" DF_PKG "/dfmod",
};

/* ---- 属性检测：伪造返回值 ---- */
struct PropSpoof { const char* key; const char* value; };
static constexpr PropSpoof kPropSpoofs[] = {
    {"ro.debuggable", "0"},
    {"ro.secure", "1"},
    {"ro.build.tags", "release-keys"},
    {"ro.build.type", "user"},
    {"ro.kernel.qemu", ""},
    {"ro.boot.verifiedbootstate", "green"},
    {"ro.bootflashlock.state", "locked"},
    {"persist.sys.usb.config", "none"},
    {"init.svc.su_kmsg", ""},
    {"ro.magisk.safemode", ""},
};

/* =======================================================================
 *  UE4 偏移表（Delta Force 移动端，UE4.2x 定制分支）
 *  全部按版本填；解析器见 ue/ue.cpp 里的模式扫描兜底。
 * ======================================================================= */
struct Offsets {
    // 模块内 RVA
    uint64_t GWorld        = 0x0;   // UWorld**
    uint64_t GNames        = 0x0;   // FNamePool*
    uint64_t GObjects      = 0x0;   // TUObjectArray*
    uint64_t ProcessInternalCmd = 0x0; // UGameEngine::Tick 附近，用于主循环挂载

    // UObject
    uint64_t ObjectName    = 0x18;  // FField* / FName 位置
    uint64_t ObjectClass   = 0x10;
    uint64_t ObjectOuter   = 0x20;

    // UWorld
    uint64_t World_OwningGameInstance = 0x610;
    uint64_t World_Level                = 0x38;
    uint64_t World_SpecificActors       = 0xEE8; // 若引擎裁剪了持久关卡数组则用这个

    // ULevel
    uint64_t Level_Actors      = 0xA0;
    uint64_t Level_ActorsNum   = 0xA8;

    // AActor
    uint64_t Actor_RootComponent   = 0x130;
    uint64_t Actor_PlayerController= 0x418;
    uint64_t Actor_Mesh            = 0x2D8;   // USkeletalMeshComponent
    uint64_t Actor_Health          = 0x11C8;  // float / UProperty，按版本改
    uint64_t Actor_TeamId          = 0x12A4;
    uint64_t Actor_IsAlive         = 0x12B0;  // uint8
    uint64_t Actor_BoneArray       = 0x6B0;   // FTransform* (Components->ComponentSpaceTransforms)

    // USceneComponent
    uint64_t Comp_Position = 0x1B0;   // FVector (relative)
    uint64_t Comp_WorldPos = 0x1EC;   // FVector (component space / bounds)

    // APlayerController / UPlayer
    uint64_t PC_PlayerCameraManager = 0x458;
    uint64_t PC_PlayerControlRotation = 0x1B0; // FRotator in PlayerController
    uint64_t PC_Pawn                = 0x550;
    uint64_t PC_Player              = 0x410;
    uint64_t Player_PC              = 0x40;

    // APlayerCameraManager
    uint64_t Cam_POV             = 0x210; // FMinimalViewInfo
    uint64_t Cam_POV_Location    = 0x0;   // +0x0
    uint64_t Cam_POV_Rotation    = 0x28;  // +0x28
    uint64_t Cam_POV_FOV         = 0x38;  // +0x38

    // UGamePlayerInput / 输入
    uint64_t Input_AddMouseReward = 0x0;  // 函数 RVA，用于自瞄注入而非写旋转

    // 时间缩放
    uint64_t WorldTimeDilation   = 0x3C8; // AActor::CustomTimeDilation
    uint64_t GameSpeedScalar     = 0x0;   // UGameplayStatics 相关

    // 武器
    uint64_t Weapon_CurrentWeapon = 0x1A80; // APawn -> CurrentWeapon
    uint64_t Weapon_LastFireTime  = 0x8C0;  // float
    uint64_t Weapon_ShotIndex     = 0x8C4;  // int32

    // Actor 可见性
    uint64_t Actor_bHidden       = 0x5A;   // uint8 位域

    // 引擎
    uint64_t Engine_Time         = 0x0;    // UWorld::TimeSeconds 的 RVA 兜底
};

extern Offsets g_off;

/* =======================================================================
 *  功能开关与参数（由悬浮菜单写入，见 ui/menu.cpp）
 * ======================================================================= */
struct EspCfg {
    bool  enabled       = true;
    bool  box           = true;
    bool  skeleton      = true;
    bool  headDot       = true;
    bool  distance      = true;
    bool  health        = true;
    bool  name          = false;   // 名字需要 FName 解析，开销大
    bool  lines         = false;   // 屏幕底部引线
    float maxDist       = 350.0f;  // 米
    float lineThickness = 1.6f;
};

struct AimCfg {
    bool  enabled       = false;
    int   bone          = 2;       // 0=pelvis 1=spine 2=head 3=neck
    float fov           = 14.0f;   // 屏幕像素半径
    float smoothing   = 8.0f;      // 越大越慢
    float maxDist       = 260.0f;
    bool  visibleOnly   = true;
    bool  ignoreDowned  = true;
    bool  sticky        = true;    // 锁定目标直到击杀/超距
    float deadzone      = 1.2f;    // 命中中心后不再移动，防抖
    int   key           = 0;       // 0=常开 1=按住开火键 2=自定义热区
    float triggerBot    = 0.0f;    // >0: 命中框内自动开火（像素容差）
};

struct RcsCfg {
    bool  enabled       = false;
    float vertical      = 1.00f;   // 纵向补偿倍率
    float horizontal    = 0.35f;   // 横向
    float smooth        = 0.60f;
    int   startShot     = 3;       // 第几发开始压枪
    float maxPitch      = 12.0f;   // 单帧补偿上限（度）
};

struct MiscCfg {
    bool  speedHack     = false;   // CustomTimeDilation
    float speedMul      = 1.7f;
    bool  noRecoilAnim  = false;   // 直接清零后坐力动画曲线
    bool  infiniteAmmo  = false;
    bool  espThroughSmoke = false; // 关闭特效剔除
    bool  antiScreenshot = true;   // 屏蔽截屏检测
    bool  hideFromReplay = true;   // 不上报本地回放缓冲
};

struct Config {
    EspCfg  esp;
    AimCfg  aim;
    RcsCfg  rcs;
    MiscCfg misc;
    bool    masterEnabled = true;
    volatile uint32_t revision = 0;   // 每次改动自增，工作线程据此刷新
};

extern Config g_cfg;

/* ---- 配置热加载（core/cfg.cpp）：设置界面改 dfmod.cfg 后立刻生效 ---- */
void df_cfg_set_path(const char* path);
void df_cfg_poll();

/* ---- 反检测层开关 ---- */
struct DetectCfg {
    bool hideMaps        = true;   // /proc/self/maps 过滤
    bool hideSolist      = true;   // 从 linker 链表摘除
    bool unlinkFile      = true;   // 加载后立即 unlink，只留内存映射
    bool syscallBypass   = true;   // 内部全部走 SVC，不经过被 hook 的 libc
    bool shadowCleanFile = true;   // 对 libUE4.so 的 fd 读请求返回原始干净内容
    bool spoofProps      = true;
    bool blockDlopen     = true;
    bool fakePtrace      = true;
    bool killSwallow     = true;
    bool hideTask        = true;
    bool patchScanThread = true;   // 定位 ACE 扫描函数直接短路
};
extern DetectCfg g_detect;

} // namespace df
