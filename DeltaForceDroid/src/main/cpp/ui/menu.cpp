#include "df_features.h"
#include "df_config.h"
#include "memscan.h"
#include <android/log.h>
#include <jni.h>

#define LOGM2(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/menu", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  悬浮菜单 JNI 桥
 *  免 root：用游戏进程自己的 WindowManager 加 overlay 窗口（同进程
 *  不需要 SYSTEM_ALERT_WINDOW 跨应用授权），Java 侧画 UI，这里改配置。
 * ======================================================================= */

static void bump() { __atomic_add_fetch(&g_cfg.revision, 1, __ATOMIC_SEQ_CST); }

extern "C" {

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetMaster(JNIEnv*, jclass, jboolean v) {
    g_cfg.masterEnabled = v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetEsp(JNIEnv*, jclass, jint what, jboolean v) {
    switch (what) {
        case 0: g_cfg.esp.enabled  = v; break;
        case 1: g_cfg.esp.box      = v; break;
        case 2: g_cfg.esp.skeleton = v; break;
        case 3: g_cfg.esp.headDot  = v; break;
        case 4: g_cfg.esp.distance = v; break;
        case 5: g_cfg.esp.health   = v; break;
        case 6: g_cfg.esp.lines    = v; break;
    }
    bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetEspDist(JNIEnv*, jclass, jfloat v) {
    g_cfg.esp.maxDist = v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetAim(JNIEnv*, jclass, jint what, jboolean v) {
    switch (what) {
        case 0: g_cfg.aim.enabled = v; break;
        case 1: g_cfg.aim.visibleOnly = v; break;
        case 2: g_cfg.aim.sticky = v; break;
    }
    bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetAimFov(JNIEnv*, jclass, jfloat v) {
    g_cfg.aim.fov = v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetAimSmooth(JNIEnv*, jclass, jfloat v) {
    g_cfg.aim.smoothing = v < 1.f ? 1.f : v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetAimBone(JNIEnv*, jclass, jint v) {
    g_cfg.aim.bone = v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetRcs(JNIEnv*, jclass, jboolean v) {
    g_cfg.rcs.enabled = v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetRcsVertical(JNIEnv*, jclass, jfloat v) {
    g_cfg.rcs.vertical = v; bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetMisc(JNIEnv*, jclass, jint what, jboolean v) {
    switch (what) {
        case 0: g_cfg.misc.speedHack       = v; break;
        case 1: g_cfg.misc.noRecoilAnim    = v; break;
        case 2: g_cfg.misc.infiniteAmmo    = v; break;
        case 3: g_cfg.misc.espThroughSmoke = v; break;
        case 4: g_cfg.misc.antiScreenshot  = v; break;
        case 5: g_cfg.misc.hideFromReplay  = v; break;
    }
    bump();
}

JNIEXPORT void JNICALL
Java_com_dfmod_Menu_nativeSetSpeed(JNIEnv*, jclass, jfloat v) {
    g_cfg.misc.speedMul = v; bump();
}

/* 状态回读：[0]实体数 [1]本地有效 [2]自瞄开 [3]ESP开 [4]屏宽 [5]屏高 */
JNIEXPORT jint JNICALL
Java_com_dfmod_Menu_nativeGetStatus(JNIEnv* env, jclass, jfloatArray out) {
    if (!out || !env) return 0;
    float buf[6];
    FrameData* f = frame_current();
    buf[0] = (float)f->entCount;
    buf[1] = f->local.valid ? 1.f : 0.f;
    buf[2] = g_cfg.aim.enabled ? 1.f : 0.f;
    buf[3] = g_cfg.esp.enabled ? 1.f : 0.f;
    buf[4] = g_vk_extent_w();
    buf[5] = g_vk_extent_h();
    jsize cap = env->GetArrayLength(out);
    jsize n = cap < 6 ? cap : 6;
    env->SetFloatArrayRegion(out, 0, n, buf);
    return n;
}

} // extern "C"

void menu_init(void* activity) {
    (void)activity;
    LOGM2("menu bridge ready");
}

void menu_toggle() {
    g_cfg.masterEnabled = !g_cfg.masterEnabled;
    bump();
}

void menu_tick() {}

} // namespace df
