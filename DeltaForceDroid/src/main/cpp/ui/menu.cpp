#include "df_features.h"
#include "df_config.h"
#include "memscan.h"
#include <android/log.h>
#include <jni.h>
#include <pthread.h>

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

/* =======================================================================
 *  悬浮菜单自举：等游戏 Activity 出现，反射拿 ActivityThread.mActivities，
 *  把第一个 Activity 交给 Java 侧 com.dfmod.Menu.show()。
 *  免重装 = 同进程，所以游戏自己的 WindowManager 直接能加 overlay。
 * ======================================================================= */

static JavaVM* g_vm = nullptr;
static volatile int g_menu_shown = 0;

static jobject find_top_activity(JNIEnv* env) {
    jclass at = env->FindClass("android/app/ActivityThread");
    if (!at) { env->ExceptionClear(); return nullptr; }
    jmethodID cur = env->GetStaticMethodID(at, "currentActivityThread", "()Landroid/app/ActivityThread;");
    if (!cur) { env->ExceptionClear(); return nullptr; }
    jobject thread = env->CallStaticObjectMethod(at, cur);
    if (!thread) { env->ExceptionClear(); return nullptr; }

    jfieldID fa = env->GetFieldID(at, "mActivities", "Landroid/util/ArrayMap;");
    if (!fa) { env->ExceptionClear(); return nullptr; }
    jobject map = env->GetObjectField(thread, fa);
    if (!map) { env->ExceptionClear(); return nullptr; }

    jclass am = env->GetObjectClass(map);
    jmethodID vals = env->GetMethodID(am, "values", "()Ljava/util/Collection;");
    jobject coll = vals ? env->CallObjectMethod(map, vals) : nullptr;
    if (!coll) { env->ExceptionClear(); return nullptr; }

    jclass cl = env->GetObjectClass(coll);
    jmethodID toArray = env->GetMethodID(cl, "toArray", "()[Ljava/lang/Object;");
    jobjectArray arr = toArray ? (jobjectArray)env->CallObjectMethod(coll, toArray) : nullptr;
    if (!arr) { env->ExceptionClear(); return nullptr; }

    jsize n = env->GetArrayLength(arr);
    for (jsize i = 0; i < n; ++i) {
        jobject rec = env->GetObjectArrayElement(arr, i);
        if (!rec) continue;
        jclass rc = env->GetObjectClass(rec);
        jfieldID af = env->GetFieldID(rc, "activity", "Landroid/app/Activity;");
        if (!af) { env->ExceptionClear(); env->DeleteLocalRef(rec); continue; }
        jobject act = env->GetObjectField(rec, af);
        env->DeleteLocalRef(rec);
        if (act) return act;   // 局部引用交给调用方
    }
    return nullptr;
}

static void* menu_thread(void*) {
    JNIEnv* env = nullptr;
    if (g_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;

    jobject act = nullptr;
    for (int i = 0; i < 240 && !act; ++i) {   // 最多等 2 分钟
        act = find_top_activity(env);
        if (!act) { sleep_ms(500); continue; }
    }
    if (!act) { LOGM2("没抓到 Activity，菜单不弹"); g_vm->DetachCurrentThread(); return nullptr; }

    // Menu 类定位：
    //   容器模式（免重装）：进程是注入器自己的，FindClass 直接命中
    //   重打包模式：Menu 打进游戏 APK，同样直接命中
    jclass menu = env->FindClass("com/dfmod/Menu");
    if (!menu) {
        env->ExceptionClear();
        // 兜底：用当前 Application 的 ClassLoader 找
        jclass at = env->FindClass("android/app/ActivityThread");
        jmethodID cur = at ? env->GetStaticMethodID(at, "currentApplication",
                "()Landroid/app/Application;") : nullptr;
        jobject app = (at && cur) ? env->CallStaticObjectMethod(at, cur) : nullptr;
        if (app && !env->ExceptionCheck()) {
            jclass ctx = env->FindClass("android/content/Context");
            jmethodID gl = ctx ? env->GetMethodID(ctx, "getClassLoader",
                    "()Ljava/lang/ClassLoader;") : nullptr;
            jobject cl = gl ? env->CallObjectMethod(app, gl) : nullptr;
            if (cl && !env->ExceptionCheck()) {
                jclass ccl = env->FindClass("java/lang/ClassLoader");
                jmethodID lc = ccl ? env->GetMethodID(ccl, "loadClass",
                        "(Ljava/lang/String;)Ljava/lang/Class;") : nullptr;
                jstring name = env->NewStringUTF("com.dfmod.Menu");
                if (lc && name) menu = (jclass)env->CallObjectMethod(cl, lc, name);
            }
        }
        env->ExceptionClear();
    }
    if (!menu) LOGM2("com.dfmod.Menu 不在 classpath");
    else {
        jmethodID show = env->GetStaticMethodID(menu, "show", "(Landroid/app/Activity;)V");
        if (show) { env->CallStaticVoidMethod(menu, show, act); g_menu_shown = 1; LOGM2("菜单已挂载"); }
        else env->ExceptionClear();
    }
    g_vm->DetachCurrentThread();
    return nullptr;
}

void menu_boot(void* vm) {
    g_vm = (JavaVM*)vm;
    pthread_t t;
    if (pthread_create(&t, nullptr, menu_thread, nullptr) == 0) pthread_detach(t);
}

int menu_is_shown() { return g_menu_shown; }

void menu_toggle() {
    g_cfg.masterEnabled = !g_cfg.masterEnabled;
    bump();
}

void menu_tick() {}

} // namespace df
