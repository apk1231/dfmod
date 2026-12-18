package com.dfmod.injector;

/** 与 native 侧 bridge.cpp 对应的 JNI 桥 */
public final class DfBridge {
    private static boolean loaded = false;

    private DfBridge() {}

    public static boolean available() {
        if (loaded) return true;
        try {
            System.loadLibrary("dfmod");
            loaded = true;
        } catch (Throwable t) {
            loaded = false;
        }
        return loaded;
    }

    /** 告诉模块配置文件（dfmod.cfg）的绝对路径 */
    public static native void setCfgPath(String path);

    /** 切换游戏内悬浮菜单 */
    public static native void toggleMenu();

    /** 立即让模块重读配置文件 */
    public static native void reloadCfg();
}