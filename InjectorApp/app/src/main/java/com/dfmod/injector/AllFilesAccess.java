package com.dfmod.injector;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Environment;
import android.provider.Settings;

import java.io.File;

/**
 * 免 root 的系统级文件授权：
 *   1. MANAGE_EXTERNAL_STORAGE —— "所有文件管理权限"，设置页一键授予
 *   2. 授予后直接 java.io.File 读写 /sdcard/Android/data/<游戏>/ 整棵树
 *      （Android 11+ 对其他应用的 Android/data 限制会被该权限豁免）
 *
 * 拿到这个权限能做什么：
 *   - 直接读写游戏外部数据目录（热更目录、Paks、files/、cache/）
 *   - 免 root 推送/修改 dfmod.cfg（模块热加载通道）
 *   - 浏览/备份/替换游戏下载的资源
 * 做不了什么：
 *   - /data/app（游戏安装目录）和 /data/data（内部存储）仍归系统管，
 *     那两个目录的代码级注入需要 root（FileInjector）或重打包（RepackActivity）
 */
public final class AllFilesAccess {
    private AllFilesAccess() {}

    public static final String GAME_EXT = "/sdcard/Android/data/" + FileInjector.GAME_PKG;
    public static final String GAME_EXT_FILES = GAME_EXT + "/files";

    public static boolean granted() {
        return Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager();
    }

    /** 跳系统设置页，让用户点"允许访问所有文件" */
    public static void request(Activity act) {
        try {
            act.startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                    Uri.parse("package:" + act.getPackageName())));
        } catch (Exception e) {
            act.startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
        }
    }

    /** 兼容 Android 10 及以下：运行时存储权限 */
    public static void requestLegacy(Activity act, int requestCode) {
        if (Build.VERSION.SDK_INT >= 30) return;
        act.requestPermissions(new String[]{
                Manifest.permission.READ_EXTERNAL_STORAGE,
                Manifest.permission.WRITE_EXTERNAL_STORAGE}, requestCode);
    }

    public static boolean legacyGranted(Activity act) {
        if (Build.VERSION.SDK_INT >= 30) return true;
        return act.checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE)
                == PackageManager.PERMISSION_GRANTED;
    }

    /** 直接访问：游戏外部数据目录存在吗 */
    public static boolean gameExtDirExists() {
        return new File(GAME_EXT).isDirectory();
    }

    /** 列出游戏外部数据目录顶层内容（证明"直接访问"生效） */
    public static String listGameDir() {
        File f = new File(GAME_EXT_FILES);
        if (!f.isDirectory()) return GAME_EXT_FILES + " 不存在或不可读";
        StringBuilder sb = new StringBuilder(GAME_EXT_FILES + ":\n");
        File[] kids = f.listFiles();
        if (kids != null) {
            int n = 0;
            for (File k : kids) {
                sb.append("  ").append(k.isDirectory() ? "[D] " : "[F] ")
                  .append(k.getName());
                if (k.isFile()) sb.append("  (").append(k.length() / 1024).append(" KB)");
                sb.append('\n');
                if (++n >= 30) { sb.append("  ..."); break; }
            }
        }
        return sb.toString();
    }

    /** 免 root 推送配置：直接写游戏外部 files 目录，模块轮询热加载 */
    public static boolean pushCfg(android.content.Context ctx) {
        try {
            File src = new File(ctx.getFilesDir(), "dfmod.cfg");
            if (!src.exists()) return false;
            File dir = new File(GAME_EXT_FILES);
            if (!dir.isDirectory() && !dir.mkdirs()) return false;
            java.nio.file.Files.copy(src.toPath(),
                    new File(dir, "dfmod.cfg").toPath(),
                    java.nio.file.StandardCopyOption.REPLACE_EXISTING);
            return true;
        } catch (Throwable t) {
            return false;
        }
    }
}