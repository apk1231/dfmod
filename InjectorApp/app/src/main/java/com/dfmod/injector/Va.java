package com.dfmod.injector;

import android.util.Log;

import java.lang.reflect.Method;

/**
 * VirtualApp 反射封装。
 * 全部走反射：VA 的类名/签名随版本变化，硬引用会在编译期把整个 APK 拖死；
 * 反射则最坏只是运行期打一条日志。
 */
public final class Va {
    private static final String TAG = "dfmod/va";
    public static final int USER = 0;

    private static Object core;
    private static Method mStartup, mInstall, mLaunch, mInstalled, mIsInstalled, mUninstall;

    private Va() {}

    private static boolean init() {
        if (core != null) return true;
        try {
            Class<?> c = Class.forName("com.lody.virtual.client.core.VirtualCore");
            core = c.getMethod("get").invoke(null);
            for (Method m : c.getMethods()) {
                switch (m.getName()) {
                    case "startup":            if (m.getParameterCount() == 1) mStartup = m; break;
                    case "installPackage":     if (m.getParameterCount() == 2) mInstall = m; break;
                    case "launchApp":          if (m.getParameterCount() == 2) mLaunch = m; break;
                    case "getInstalledApps":   if (m.getParameterCount() == 1) mInstalled = m; break;
                    case "isAppInstalled":     if (m.getParameterCount() == 2) mIsInstalled = m; break;
                    case "uninstallPackage":   if (m.getParameterCount() == 2) mUninstall = m; break;
                }
            }
            Log.i(TAG, "core=" + core + " install=" + mInstall + " launch=" + mLaunch);
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "VA 引擎不可用: " + t);
            return false;
        }
    }

    public static boolean startup(android.content.Context ctx) {
        if (!init() || mStartup == null) return false;
        try {
            mStartup.invoke(core, ctx);
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "startup 失败: " + t);
            return false;
        }
    }

    /** 把已安装的游戏包"装"进虚拟空间：直接读它自己的 sourceDir，不需要用户选文件 */
    public static boolean install(String apkPath) {
        if (!init() || mInstall == null) return false;
        try {
            mInstall.invoke(core, apkPath, USER);
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "install 失败: " + t);
            return false;
        }
    }

    public static boolean installed(String pkg) {
        if (!init() || mIsInstalled == null) return false;
        try {
            Object r = mIsInstalled.invoke(core, pkg, USER);
            return r instanceof Boolean && (Boolean) r;
        } catch (Throwable t) {
            return false;
        }
    }

    public static boolean launch(String pkg) {
        if (!init() || mLaunch == null) return false;
        try {
            mLaunch.invoke(core, pkg, USER);
            return true;
        } catch (Throwable t) {
            Log.e(TAG, "launch 失败: " + t);
            return false;
        }
    }

    public static boolean uninstall(String pkg) {
        if (!init() || mUninstall == null) return false;
        try {
            mUninstall.invoke(core, pkg, USER);
            return true;
        } catch (Throwable t) {
            return false;
        }
    }

    public static int installedCount() {
        if (!init() || mInstalled == null) return 0;
        try {
            Object r = mInstalled.invoke(core, USER);
            if (r instanceof java.util.List) return ((java.util.List<?>) r).size();
            if (r instanceof Object[]) return ((Object[]) r).length;
            return 0;
        } catch (Throwable t) {
            return 0;
        }
    }
}