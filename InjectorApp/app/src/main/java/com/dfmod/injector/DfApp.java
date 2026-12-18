package com.dfmod.injector;

import android.app.Application;
import android.content.Context;
import android.os.Build;
import android.util.Log;

import java.io.File;

/**
 * 宿主 Application。两种身份：
 *   - 宿主进程：启动 VA 虚拟引擎
 *   - 虚拟进程（:pN，游戏实际运行的进程）：把 libdfmod.so 直接加载进来
 *     —— 这就是"免重装注入"：模块先于 libUE4.so 存在，JNI_OnLoad 里的
 *     init_thread 会轮询等待游戏主模块出现，出现后立刻上 hook。
 */
public class DfApp extends Application {
    private static final String TAG = "dfmod/app";

    @Override
    protected void attachBaseContext(Context base) {
        super.attachBaseContext(base);

        // Android 12+ 隐藏 API 豁免，VA 引擎依赖框架内部方法
        try {
            if (Build.VERSION.SDK_INT >= 28) {
                Class<?> hb = Class.forName("org.lsposed.hiddenapibypass.HiddenApiBypass");
                hb.getMethod("addHiddenApiExemptions", String[].class)
                  .invoke(null, (Object) new String[]{"L"});
            }
        } catch (Throwable t) {
            Log.w(TAG, "hidden api bypass 不可用: " + t);
        }

        String pn = processName();
        boolean guest = pn != null && pn.contains(":p");

        if (guest) {
            // 虚拟进程：注入模块
            try {
                System.loadLibrary("dfmod");
                File cfg = new File(getFilesDir(), "dfmod.cfg");
                DfBridge.setCfgPath(cfg.getAbsolutePath());
                Log.i(TAG, "模块已注入进程 " + pn);
            } catch (Throwable t) {
                Log.e(TAG, "libdfmod.so 加载失败: " + t);
            }
        } else {
            // 宿主进程：拉起虚拟引擎
            try {
                Va.startup(this);
            } catch (Throwable t) {
                Log.e(TAG, "VA startup 失败: " + t);
            }
        }
    }

    private String processName() {
        try {
            if (Build.VERSION.SDK_INT >= 28) return getProcessName();
            byte[] raw = new byte[256];
            java.io.FileInputStream in = new java.io.FileInputStream("/proc/self/cmdline");
            int n = in.read(raw);
            in.close();
            return n > 0 ? new String(raw, 0, n).trim() : null;
        } catch (Throwable t) {
            return null;
        }
    }
}