// JNI 桥：Java 侧 DfBridge -> native
#include <jni.h>
#include "df_features.h"
#include "df_config.h"

extern "C" JNIEXPORT void JNICALL
Java_com_dfmod_injector_DfBridge_setCfgPath(JNIEnv* env, jclass, jstring path) {
    if (!path) return;
    const char* p = env->GetStringUTFChars(path, nullptr);
    if (p) {
        df::df_cfg_set_path(p);
        env->ReleaseStringUTFChars(path, p);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_dfmod_injector_DfBridge_toggleMenu(JNIEnv*, jclass) {
    df::menu_toggle();
}

extern "C" JNIEXPORT void JNICALL
Java_com_dfmod_injector_DfBridge_reloadCfg(JNIEnv*, jclass) {
    df::df_cfg_poll();
}