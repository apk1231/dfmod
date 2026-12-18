package com.dfmod;

import android.app.Application;

/**
 * 备选注入点：appComponentFactory 代理。
 *
 * 什么时候用它：当 libUE4.so 自带文件哈希校验（改了 DT_NEEDED 就起不来）
 * 时走这条路径 —— 不动任何 so 的字节，只改 AndroidManifest 一行 +
 * 追加一个很小的 dex。
 *
 * 接入步骤（手动，一次性）：
 *   1) apktool d 游戏.apk
 *   2) AndroidManifest.xml 的 <application ...> 上加：
 *        android:appComponentFactory="com.dfmod.Injector"
 *   3) 编译成 dex 追加进 APK：
 *        $NDK/toolchains/llvm/prebuilt/<host>/bin/..  # 用 JDK 即可
 *        javac -source 8 -target 8 -d build Injector.java
 *        d8 --min-api 26 --lib android.jar --output build/classes.dex build/com/dfmod/*.class
 *        zip -j 未签名.apk build/classes.dex          # 名字用 classes2.dex 避免覆盖
 *   4) 重打包 + 对齐 + 签名（同 onekey.py 的后两步）
 *
 * System.loadLibrary 在构造函数里执行，此时游戏主 so 还没加载，
 * 我们的 JNI_OnLoad 先跑完，反检测层先就位。
 */
public final class Injector extends android.app.AppComponentFactory {

    private static boolean loaded;

    public Injector() {
        super();
        load();
    }

    private static synchronized void load() {
        if (loaded) return;
        loaded = true;
        try {
            System.loadLibrary("dfmod");
        } catch (Throwable t) {
            // 加载失败不能崩游戏：静默退出，模块不生效
            android.util.Log.e("dfmod", "load failed: " + t);
        }
    }

    /** 原包若已声明自己的 Factory，需要把调用转发过去。 */
    @Override
    public Application instantiate(String className, Class cls) {
        load();
        return (Application) super.instantiate(className, cls);
    }
}
