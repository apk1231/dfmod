#include "df_features.h"
#include "antidetect.h"
#include "df_config.h"
#include "elfmod.h"
#include "hook.h"
#include "memscan.h"
#include "shadow.h"
#include "sys.h"
#include <android/log.h>
#include <jni.h>
#include <pthread.h>
#include <unistd.h>

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "dfmod", __VA_ARGS__)

namespace df {

/* ---- ESP 后端派发 ---- */
static int g_backend = 0;   // 0=none 1=vulkan 2=gl

void esp_draw(FrameData* f) {
    if (!g_cfg.masterEnabled) return;
    if (g_backend == 1) esp_draw_vk(f);
    else if (g_backend == 2) esp_draw_gl(f);
}

/* ---- 主工作循环：自瞄/压枪/杂项，跟随 UE worker 一起跑 ---- */
static void* feature_loop(void*) {
    while (true) {
        FrameData* f = frame_current();
        if (g_cfg.masterEnabled && f->local.valid) {
            aimbot_tick(f);
            recoil_tick(f);
            misc_tick(f);
        }
        sleep_ms(8);
    }
    return nullptr;
}

/* ---- 渲染线程侧：每帧把当前快照画出去 ----
 *  由 vkCmdEndRenderPass / eglSwapBuffers hook 间接驱动，
 *  这里只负责在 hook 里调用 esp_draw(frame_current())。
 *  为避免在 hook 里做重活，esp_draw 只做投影+顶点填充。
 */

static void install_esp_backend() {
    // 优先 Vulkan（三角洲行动移动端默认 Vulkan RHI）
    if (module_base(DF_VULKAN_ICD)) {
        esp_vulkan_install();
        g_backend = 1;
        return;
    }
    if (module_base("libEGL.so")) {
        esp_gl_install();
        g_backend = 2;
        return;
    }
    LOG("no render backend found yet, retry later");
}

static void* init_thread(void*) {
    // 1. 等主模块加载
    for (int i = 0; i < 600; ++i) {
        if (module_base(DF_MAIN_SO)) break;
        sleep_ms(100);
    }
    if (!module_base(DF_MAIN_SO)) {
        LOG("libUE4.so never loaded, abort");
        return nullptr;
    }
    LOG("libUE4.so at %lx", (unsigned long)module_base(DF_MAIN_SO));

    // 2. 反检测先上（在解析偏移前，避免被扫）
    antidetect_init();

    // 3. 偏移解析 + 数据线程
    ue_worker_start();

    // 4. 渲染 hook（等 Vulkan/EGL 出现）
    for (int i = 0; i < 300; ++i) {
        if (module_base(DF_VULKAN_ICD) || module_base("libEGL.so")) break;
        sleep_ms(100);
    }
    install_esp_backend();

    // 5. 功能 hook（后坐力/弹药/回放）
    recoil_hook_install();
    misc_install_hooks();

    // 6. 功能循环
    pthread_t t;
    pthread_create(&t, nullptr, feature_loop, nullptr);

    LOG("dfmod ready (backend=%d)", g_backend);
    return nullptr;
}

} // namespace df

/* =======================================================================
 *  入口：JNI_OnLoad
 *  加载方式见 loader/README.md：
 *    A. 重打包注入（把 libdfmod.so 塞进 APK，在 libUE4.so 的 DT_NEEDED
 *       前面加一项，或 patch libUE4.so 的 JNI_OnLoad 链）
 *    B. VirtualApp 容器（免 root 多开框架里加载）
 * ======================================================================= */

extern "C" __attribute__((visibility("default")))
jint JNI_OnLoad(JavaVM* vm, void*) {
    JNIEnv* env = nullptr;
    if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK)
        return JNI_ERR;

    LOG("JNI_OnLoad, tid=%d", (int)df::sys_gettid());

    // 缓存 JavaVM：悬浮菜单线程要 attach 上来调 Java（免重装 = 同进程加载）
    df::menu_boot(vm);

    pthread_t t;
    pthread_create(&t, nullptr, df::init_thread, nullptr);
    pthread_detach(t);

    return JNI_VERSION_1_6;
}

/* 备用入口：如果走 dlopen 注入（无 JNI 环境），用 constructor */
extern "C" __attribute__((constructor))
void dfmod_ctor() {
    // JNI_OnLoad 优先；constructor 只在非 APK 注入场景触发
    // 这里不做重复初始化，靠 init_thread 里的幂等检查
}
