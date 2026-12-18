#include "df_features.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <cmath>
#include <sys/mman.h>

#define LOGM(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/misc", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  杂项功能
 * ======================================================================= */

/* ---- 加速：写 AActor::CustomTimeDilation ---- */
void misc_speed(FrameData* f) {
    if (!f->local.pawn) return;
    uintptr_t addr = f->local.pawn + g_off.WorldTimeDilation;
    float cur = 0;
    if (!mem_read(addr, cur)) return;
    float want = g_cfg.misc.speedHack ? g_cfg.misc.speedMul : 1.0f;
    if (cur != want) {
        mem_write(addr, want);
        LOGM("speed: %f -> %f", cur, want);
    }
}

/* ---- 无限弹药：hook 弹药消耗 ---- */
namespace {
typedef void (*PFN_DecAmmo)(void* weapon, int count);
PFN_DecAmmo real_DecAmmo = nullptr;

void my_DecAmmo(void* weapon, int count) {
    if (g_cfg.misc.infiniteAmmo) return;   // 直接吞掉扣弹
    if (real_DecAmmo) real_DecAmmo(weapon, count);
}
} // namespace

/* ---- 截屏检测屏蔽：hook SurfaceControl / FLAG_SECURE 检测 ---- */
namespace {
int (*real_getWindowFlags)(void* env, void* activity) = nullptr;
int my_getWindowFlags(void* env, void* activity) {
    int f = real_getWindowFlags(env, activity);
    return f & ~0x00002000;   // 去掉 FLAG_SECURE
}
} // namespace

/* ---- 烟雾/特效剔除：把体积雾的可见性置 false ---- */
void misc_smoke(FrameData* f) {
    if (!g_cfg.misc.espThroughSmoke) return;
    // 遍历 UWorld->PersistentLevel 里名字含 "VolumetricFog" / "Smoke" 的 Actor
    uintptr_t gworld = read_ptr(module_base(DF_MAIN_SO) + g_off.GWorld);
    uintptr_t level = read_ptr(gworld + g_off.World_Level);
    uintptr_t arr = read_ptr(level + g_off.Level_Actors);
    int n = read_i32(level + g_off.Level_ActorsNum);
    if (!arr || n <= 0) return;
    for (int i = 0; i < n; ++i) {
        uintptr_t a = read_ptr(arr + (size_t)i * 8);
        if (!a) continue;
        uintptr_t cls = read_ptr(a + g_off.ObjectClass);
        if (!cls) continue;
        char name[64];
        read_cstr(cls + g_off.ObjectName, name, sizeof(name));
        if (__builtin_strstr(name, "Volumetric") ||
            __builtin_strstr(name, "Fog") ||
            __builtin_strstr(name, "Smoke")) {
            // bHidden = true
            uint8_t hidden = 1;
            mem_write(a + g_off.Actor_bHidden, hidden);
        }
    }
}

/* ---- 本地回放缓冲屏蔽：防止 ACE 上传本地录屏数据 ---- */
void misc_replay(FrameData* f) {
    if (!g_cfg.misc.hideFromReplay) return;
    uintptr_t base = module_base(DF_MAIN_SO);
    uintptr_t fn = scan_aob_pattern_module(
        "FF C3 01 D1 FD 7B 01 A9",   // 占位：回放上传函数特征
        DF_MAIN_SO);
    if (fn) {
        uintptr_t ret = 0xD65F03C0u;
        sys_mprotect((void*)(fn & ~0xFFFULL), 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC);
        __builtin_memcpy((void*)fn, &ret, 4);
        __builtin___clear_cache((char*)fn, (char*)(fn + 4));
        LOGM("replay upload stubbed at %lx", (unsigned long)fn);
    }
}

void misc_tick(FrameData* f) {
    misc_speed(f);
    misc_smoke(f);
}

void misc_install_hooks() {
    // 扣弹函数
    uintptr_t dec = sym_in_module(DF_MAIN_SO, "_ZN14AWeaponBase10DecAmmoBy1Ev");
    if (dec) hook_install(dec, (void*)my_DecAmmo, (void**)&real_DecAmmo);

    // 截屏检测
    void* env = nullptr;
    (void)env;
    // 实际在 JNI 层 hook getWindowFlags，见 ui/menu.cpp

    // 回放
    misc_replay(nullptr);
}

} // namespace df
