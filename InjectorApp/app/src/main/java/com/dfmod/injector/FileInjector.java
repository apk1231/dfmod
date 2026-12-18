package com.dfmod.injector;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;

/**
 * 文件注入：不动 APK、不重装、不开虚拟机。
 *
 * 1. 找到游戏真实安装目录 /data/app/~~*/com.proxima.dfc-*/lib/arm64
 * 2. 备份 libUE4.so -> libUE4.so.dfmod.bak
 * 3. 把 libdfmod.so 放进同一个 lib 目录（加载器搜索路径天然包含）
 * 4. 用 ElfInjector 给 libUE4.so 原地加一条 DT_NEEDED libdfmod.so
 * 5. 修权限/属主/SELinux 标签，游戏从桌面正常启动即被注入
 *
 * 还原：用备份覆盖回去，删掉 libdfmod.so，游戏恢复原样。
 */
public final class FileInjector {
    private static final String TAG = "dfmod/fileinj";
    public static final String GAME_PKG = "com.proxima.dfc";
    public static final String MOD_SO = "libdfmod.so";
    public static final String MAIN_SO = "libUE4.so";
    public static final String BAK_SUFFIX = ".dfmod.bak";

    private FileInjector() {}

    /** 游戏的 native lib 目录，如 /data/app/~~xYz/com.proxima.dfc-aBc/lib/arm64 */
    public static String findGameLibDir() {
        String r = RootShell.exec(
                "ls -d /data/app/*/com.proxima.dfc*/lib/arm64 2>/dev/null"
                        + " || ls -d /data/app/com.proxima.dfc*/lib/arm64 2>/dev/null"
                        + " || ls -d /data/app/*/com.proxima.dfc*/lib/arm 2>/dev/null", 8000);
        if (r == null) return null;
        for (String line : r.split("\n")) {
            line = line.trim();
            if (line.startsWith("/data/app/")) return line;
        }
        return null;
    }

    /** 游戏的 files 目录（配置文件放这里，模块以游戏 uid 运行时能读） */
    public static String gameFilesDir() {
        return "/data/data/" + GAME_PKG + "/files";
    }

    public static boolean injected() {
        String dir = findGameLibDir();
        if (dir == null) return false;
        String r = RootShell.exec("ls " + dir + "/" + MAIN_SO + BAK_SUFFIX, 5000);
        return r != null && r.contains(MAIN_SO + BAK_SUFFIX);
    }

    /** 注入。返回 null=成功，否则是错误说明 */
    public static String inject(Context ctx) {
        if (!RootShell.hasRoot()) return "没有 root 授权";

        String libDir = findGameLibDir();
        if (libDir == null) return "没找到游戏安装目录（游戏装了吗？）";

        // 1. 从 APK assets 取出 libdfmod.so
        File modSo = extractAsset(ctx, MOD_SO);
        if (modSo == null) return "APK 里没有 " + MOD_SO;

        // 2. 备份 libUE4.so（只备份一次）
        String r = RootShell.exec(
                "if [ ! -f " + libDir + "/" + MAIN_SO + BAK_SUFFIX + " ]; then"
                        + " cp " + libDir + "/" + MAIN_SO + " " + libDir + "/" + MAIN_SO + BAK_SUFFIX
                        + " && chmod 644 " + libDir + "/" + MAIN_SO + BAK_SUFFIX + "; fi"
                        + " && chown --reference=" + libDir + "/" + MAIN_SO
                        + " " + libDir + "/" + MAIN_SO + BAK_SUFFIX, 20000);
        if (r == null) return "备份 libUE4.so 失败";

        // 2.5 检查 libUE4.so 是不是实体文件
        //     extractNativeLibs=false 的包，lib 目录里只是指向 base.apk 的软链接，
        //     真正的代码在 APK 里，原地补丁无效 —— 那种只能走重打包。
        String link = RootShell.exec("readlink " + libDir + "/" + MAIN_SO, 5000);
        if (link != null && link.trim().startsWith("/data/app/")) {
            return "这个包 extractNativeLibs=false（libUE4.so 是软链接进 base.apk），"
                    + "原地文件注入无效，请走重打包模式";
        }

        // 3. 把 libUE4.so 拉到我们的外部目录（root 重定向，避免 shell 字符串截断大文件），
        //    本地加 DT_NEEDED，再推回去
        File work = ctx.getExternalFilesDir(null);
        if (work == null) work = ctx.getCacheDir();
        File mainSo = new File(work, MAIN_SO);
        r = RootShell.exec("cat " + libDir + "/" + MAIN_SO + " > " + mainSo.getAbsolutePath(), 120000);
        if (r == null || mainSo.length() < 1024 * 1024)
            return "拉取 libUE4.so 失败（大小 " + mainSo.length() + "）";

        File patched = new File(work, MAIN_SO + ".patched");
        try {
            ElfInjector.Result res = ElfInjector.inject(mainSo, patched, MOD_SO);
            Log.i(TAG, "patched: " + res);
        } catch (Throwable t) {
            return "DT_NEEDED 注入失败: " + t;
        }

        // 4. 推回：模块 so + 改过的 libUE4.so
        if (!RootShell.push(patched, libDir + "/" + MAIN_SO, null))
            return "写回 libUE4.so 失败";
        if (!RootShell.push(modSo, libDir + "/" + MOD_SO, null))
            return "写入 " + MOD_SO + " 失败";
        RootShell.exec("chown system:system " + libDir + "/" + MAIN_SO
                + " " + libDir + "/" + MOD_SO
                + " && chmod 644 " + libDir + "/" + MAIN_SO + " " + libDir + "/" + MOD_SO
                + " && restorecon " + libDir + "/" + MAIN_SO + " " + libDir + "/" + MOD_SO, 15000);

        // 5. 配置文件放进游戏 files 目录（模块轮询它，游戏内实时生效）
        writeCfg(ctx);

        return null;
    }

    /** 还原：备份覆盖回去 + 删模块 so */
    public static String restore() {
        String libDir = findGameLibDir();
        if (libDir == null) return "没找到游戏目录";
        String r = RootShell.exec(
                "if [ -f " + libDir + "/" + MAIN_SO + BAK_SUFFIX + " ]; then"
                        + " cat " + libDir + "/" + MAIN_SO + BAK_SUFFIX + " > " + libDir + "/" + MAIN_SO
                        + " && rm -f " + libDir + "/" + MAIN_SO + BAK_SUFFIX
                        + " " + libDir + "/" + MOD_SO
                        + " && restorecon " + libDir + "/" + MAIN_SO + "; fi", 30000);
        return r == null ? "还原失败" : null;
    }

    /** 把当前设置写到游戏 files 目录，模块每秒轮询 mtime 热更新 */
    public static boolean writeCfg(Context ctx) {
        try {
            File src = new File(ctx.getFilesDir(), "dfmod.cfg");
            if (!src.exists()) {
                // 首次：写一份默认配置
                java.io.PrintWriter w = new java.io.PrintWriter(src);
                w.println("masterEnabled=1");
                w.println("esp.enabled=1");
                w.println("esp.box=1");
                w.println("esp.skeleton=1");
                w.println("esp.headDot=1");
                w.println("esp.distance=1");
                w.println("esp.health=1");
                w.println("esp.maxDist=35000");
                w.println("aim.enabled=0");
                w.println("aim.fov=1400");
                w.println("aim.smoothing=800");
                w.println("aim.maxDist=26000");
                w.println("rcs.enabled=0");
                w.println("rcs.vertical=100");
                w.println("rcs.horizontal=35");
                w.println("rcs.startShot=300");
                w.println("misc.speedHack=0");
                w.println("misc.speedMul=170");
                w.close();
            }
            String files = gameFilesDir();
            RootShell.exec("mkdir -p " + files, 8000);
            // 游戏的 uid：从 dumpsys 拿，拿不到就 system:system
            String uid = RootShell.exec(
                    "stat -c '%U:%G' /data/data/" + GAME_PKG, 8000);
            String owner = (uid != null && uid.contains(":")) ? uid.trim() : "system:system";
            return RootShell.push(src, files + "/dfmod.cfg", owner);
        } catch (Throwable t) {
            Log.e(TAG, "writeCfg: " + t);
            return false;
        }
    }

    private static File extractAsset(Context ctx, String name) {
        try (InputStream in = ctx.getAssets().open(name)) {
            File out = new File(ctx.getCacheDir(), name);
            FileOutputStream fo = new FileOutputStream(out);
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) fo.write(buf, 0, n);
            fo.close();
            return out;
        } catch (Throwable t) {
            Log.e(TAG, "extract " + name + ": " + t);
            return null;
        }
    }
}