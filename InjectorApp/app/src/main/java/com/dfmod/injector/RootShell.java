package com.dfmod.injector;

import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * root shell 封装。文件注入全部走这里：
 * 写 /data/app/<游戏>/lib/arm64 和 /data/data/<游戏>/files 需要 root。
 */
public final class RootShell {
    private static final String TAG = "dfmod/root";

    private RootShell() {}

    public static boolean hasRoot() {
        try {
            String out = exec("id", 3000);
            return out != null && out.contains("uid=0");
        } catch (Throwable t) {
            return false;
        }
    }

    /** 执行命令，返回 stdout+stderr；失败返回 null */
    public static String exec(String cmd, long timeoutMs) {
        Process p = null;
        try {
            p = new ProcessBuilder("su").start();
            final Process fp = p;
            OutputStream os = p.getOutputStream();
            os.write((cmd + "\nexit\n").getBytes("UTF-8"));
            os.flush();

            StringBuilder sb = new StringBuilder();
            Thread reader = new Thread(() -> {
                try (InputStream in = fp.getInputStream();
                     InputStream er = fp.getErrorStream()) {
                    sb.append(readAll(in)).append(readAll(er));
                } catch (Exception ignore) {}
            });
            reader.start();
            int rc = p.waitFor();
            reader.join(timeoutMs);
            Log.d(TAG, "rc=" + rc + " out=" + sb);
            return sb.toString();
        } catch (Throwable t) {
            Log.e(TAG, "exec 失败: " + t);
            if (p != null) {
                try { p.destroy(); } catch (Exception ignore) {}
            }
            return null;
        }
    }

    public static String exec(String cmd) { return exec(cmd, 15000); }

    /** 把本地文件推到设备上（先复制到我们自己能写的目录，再 su cp 过去） */
    public static boolean push(File local, String remotePath, String owner) {
        String tmp = "/data/local/tmp/" + local.getName();
        String r = exec("cp " + local.getAbsolutePath() + " " + tmp
                + " && chmod 644 " + tmp, 10000);
        if (r == null) return false;
        String ch = owner == null ? "chown system:system" : "chown " + owner;
        r = exec(ch + " 2>/dev/null; mv " + tmp + " " + remotePath
                + " && chmod 644 " + remotePath, 15000);
        return r != null;
    }

    private static String readAll(InputStream in) throws Exception {
        ByteArrayOutputStream bo = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = in.read(buf)) > 0) bo.write(buf, 0, n);
        return bo.toString("UTF-8");
    }
}