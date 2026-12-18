#include "df_features.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <cmath>
#include <sys/mman.h>

#define LOGR(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/rcs", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  后坐力动画消除
 *  UE4 里后坐力走 URecoilAnimCurve / 武器蓝图里的
 *  AWeaponBase::ApplyRecoil。两种做法：
 *    1) 把后坐力曲线资产指针置空（曲线采样返回 0）
 *    2) hook ApplyRecoil，直接 ret
 * ======================================================================= */

namespace {

typedef void (*PFN_ApplyRecoil)(void* weapon, float* params);
PFN_ApplyRecoil real_ApplyRecoil = nullptr;

void my_ApplyRecoil(void* weapon, float* params) {
    // 保留水平随机抖动，去掉垂直上抬：把 pitch 参数清零
    if (params && !g_cfg.rcs.enabled) {
        // 完全消除后坐力动画
        params[0] = 0.f;   // pitch
        params[1] = 0.f;   // yaw
    }
    if (real_ApplyRecoil) real_ApplyRecoil(weapon, params);
}

/* 后坐力曲线资产：UFloatCurve / UCurveFloat，采样函数
 * UCurveFloat::GetFloatValue(float) -> 返回 0 即无后坐力 */
float my_CurveFloat_GetFloatValue(void* curve, float t) {
    (void)curve; (void)t;
    return 0.f;
}

} // namespace

void recoil_hook_install() {
    uintptr_t base = module_base(DF_MAIN_SO);
    if (!base) return;

    // 定位 ApplyRecoil：特征码（版本相关，tools/OFFSETS.md 记录）
    uintptr_t fn = scan_aob_pattern_module(
        "FD 7B BF A9 FC 6F 01 F8",   // 占位特征
        DF_MAIN_SO);
    if (fn) {
        hook_install(fn, (void*)my_ApplyRecoil, (void**)&real_ApplyRecoil);
        LOGR("ApplyRecoil hooked at %lx", (unsigned long)fn);
    }

    // 定位 UCurveFloat::GetFloatValue
    uintptr_t curve = sym_in_module(DF_MAIN_SO, "_ZN11UCurveFloat14GetFloatValueEf");
    if (curve && !g_cfg.misc.noRecoilAnim) {
        // 只在开启"无后坐力"时 patch
        uintptr_t ret = 0xD65F03C0u;   // RET
        sys_mprotect((void*)(curve & ~0xFFFULL), 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC);
        __builtin_memcpy((void*)curve, &ret, 4);
        __builtin___clear_cache((char*)curve, (char*)(curve + 4));
        LOGR("UCurveFloat::GetFloatValue stubbed");
    }
}

/* 每帧补偿（与 aimbot.cpp 的 recoil_tick 配合，这里做纯读侧修正） */
void recoil_tick(FrameData* f) {
    if (!g_cfg.rcs.enabled || !f->local.valid) return;
    // 读武器状态，判断是否在开火
    uintptr_t weapon = read_ptr(f->local.pawn + g_off.Weapon_CurrentWeapon);
    if (!weapon) { f->local.firing = false; return; }

    float lastShot = read_f32(weapon + g_off.Weapon_LastFireTime);
    float now = read_f32(module_base(DF_MAIN_SO) + g_off.Engine_Time);
    f->local.firing = (now - lastShot) < 0.25f;
    if (f->local.firing) {
        f->local.shotIndex = read_i32(weapon + g_off.Weapon_ShotIndex);
        f->local.lastShotTime = lastShot;
    } else {
        f->local.shotIndex = 0;
    }
}

} // namespace df
