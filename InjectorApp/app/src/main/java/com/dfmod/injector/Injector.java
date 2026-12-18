package com.dfmod.injector;

import android.content.Context;
import android.net.Uri;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

/**
 * 编排：源 APK -> ELF 注入 -> 重打包(STORED+4K对齐) -> v2 签名 -> 产物。
 *
 * 全程流式：源 APK 可能 2GB+，libUE4.so 可能 800MB，
 * 除小资源外一律走临时文件，内存占用恒定在 ~8MB。
 */
public final class Injector {

    public interface Progress {
        void on(String fmt, Object... args);
    }

    private static final String DEP_NAME = "libdfmod.so";
    private static final long BIG = 4L << 20;   // 超过 4MB 的条目走临时文件

    public static File run(Context ctx, Uri apkUri, Progress cb) throws Exception {
        File work = new File(ctx.getCacheDir(), "work");
        if (!work.exists()) work.mkdirs();
        for (File f : work.listFiles()) f.delete();

        // ---- 1. 模块 so ----
        byte[] modSo = loadModuleSo(ctx);
        cb.on("模块 libdfmod.so: %,d 字节", modSo.length);

        // ---- 2. 找主 so ----
        String mainSo = findMainSo(ctx, apkUri, work, cb);
        cb.on("主模块: %s", mainSo);

        // ---- 3. ELF 注入 ----
        File mainSoFile = extract(ctx, apkUri, mainSo, new File(work, "main.so"), cb);
        ElfInjector.Result r = ElfInjector.inject(
                mainSoFile, new File(work, "main-patched.so"), DEP_NAME);
        cb.on("DT_NEEDED 注入: %s", r);
        List<String> needed = ElfInjector.readNeeded(new File(work, "main-patched.so"));
        if (!needed.contains(DEP_NAME)) throw new IOException("注入后回读失败: " + needed);
        cb.on("依赖确认: %d 项，含 %s", needed.size(), DEP_NAME);

        // ---- 4. 重打包 ----
        File unsigned = new File(work, "unsigned.apk");
        repack(ctx, apkUri, mainSo, new File(work, "main-patched.so"), modSo, unsigned, cb);
        cb.on("重打包完成: %,d 字节 / %d 项", unsigned.length(), countEntries(unsigned));

        // ---- 5. v2 签名 ----
        cb.on("生成 RSA-2048 密钥 + 自签证书...");
        java.security.KeyPair kp = MiniCert.newKeyPair();
        java.security.cert.X509Certificate cert = MiniCert.selfSign(kp);
        cb.on("APK Signature Scheme v2 签名中...");
        ApkSignerV2.sign(unsigned, kp, cert);
        cb.on("签名完成");

        // ---- 6. 终检 ----
        File out = new File(ctx.getExternalFilesDir(null), "dfmod-injected.apk");
        if (out.exists()) out.delete();
        if (!unsigned.renameTo(out)) {
            copyStream(new FileInputStream(unsigned), new FileOutputStream(out));
        }
        verify(out, mainSo, cb);
        cb.on("✓ 成品: %s (%,d 字节)", out.getName(), out.length());
        return out;
    }

    // ==================================================================
    //  模块 so：用户推的优先，否则用 assets 内置
    // ==================================================================
    private static byte[] loadModuleSo(Context ctx) throws IOException {
        File user = new File(ctx.getFilesDir(), "libdfmod.so");
        if (user.isFile() && user.length() > 0) {
            return readAll(new FileInputStream(user), user.length());
        }
        try (InputStream in = ctx.getAssets().open("libdfmod.so")) {
            byte[] b = readAll(in, 1 << 24);
            if (b.length < 1024) throw new IOException(
                    "assets 里的 libdfmod.so 无效（先在模块工程跑 tools/build.sh）");
            return b;
        }
    }

    // ==================================================================
    //  找主 so：libUE4.so > libunity > libil2cpp > libmain > 最大 so
    // ==================================================================
    private static String findMainSo(Context ctx, Uri apk, File work, Progress cb)
            throws IOException {
        List<String[]> sos = new ArrayList<>();   // {name, size}
        try (ZipInputStream z = openZip(ctx, apk)) {
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                if (e.isDirectory()) continue;
                String n = e.getName();
                if (n.startsWith("lib/arm64-v8a/") && n.endsWith(".so"))
                    sos.add(new String[]{n, String.valueOf(e.getSize())});
            }
        }
        if (sos.isEmpty()) throw new IOException("APK 里没有 arm64 so，不是 64 位包？");
        for (String pref : new String[]{"libUE4.so", "libunity.so", "libil2cpp.so", "libmain.so"}) {
            for (String[] s : sos)
                if (s[0].endsWith("/" + pref)) return s[0];
        }
        String best = sos.get(0)[0];
        long bestSize = Long.parseLong(sos.get(0)[1]);
        for (String[] s : sos) {
            long sz = Long.parseLong(s[1]);
            if (sz > bestSize) { best = s[0]; bestSize = sz; }
        }
        cb.on("没找到常见主模块，按体积选最大的 so");
        return best;
    }

    private static File extract(Context ctx, Uri apk, String name, File dst, Progress cb)
            throws IOException {
        cb.on("解出 %s ...", name);
        try (ZipInputStream z = openZip(ctx, apk)) {
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                if (e.getName().equals(name)) {
                    try (OutputStream os = new FileOutputStream(dst)) {
                        pump(z, os);
                    }
                    return dst;
                }
            }
        }
        throw new IOException("APK 里找不到 " + name);
    }

    // ==================================================================
    //  重打包
    // ==================================================================
    private static void repack(Context ctx, Uri apk, String mainSo, File patchedSo,
                               byte[] modSo, File out, Progress cb) throws IOException {
        try (ZipInputStream z = openZip(ctx, apk);
             ZipAlignWriter w = new ZipAlignWriter(new FileOutputStream(out))) {

            boolean mainDone = false;
            ZipEntry e;
            while ((e = z.getNextEntry()) != null) {
                String name = e.getName();
                if (e.isDirectory()) continue;
                if (name.startsWith("META-INF/")
                        && (name.endsWith(".SF") || name.endsWith(".RSA")
                        || name.endsWith(".DSA") || name.endsWith(".EC")
                        || name.equals("META-INF/MANIFEST.MF")))
                    continue;   // 剔除旧签名

                int[] dt = toDate(e.getTime());
                long ext = 0644L << 16;

                if (name.equals(mainSo)) {
                    // 注入后的主 so
                    w.addStored(name, patchedSo, dt, ext, ZipAlignWriter.ALIGN_SO);
                    // 模块 so 紧跟其后
                    w.addStored("lib/arm64-v8a/" + DEP_NAME, modSo, dt, ext,
                            ZipAlignWriter.ALIGN_SO);
                    mainDone = true;
                    continue;
                }

                if (name.equals("lib/arm64-v8a/" + DEP_NAME))
                    continue;   // 源包里已有的同名模块条目跳过，用我们自己的

                if (name.startsWith("lib/arm64-v8a/") && name.endsWith(".so")) {
                    // 其他 so：解到临时文件，STORED + 对齐
                    File tmp = File.createTempFile("so", null, out.getParentFile());
                    try (OutputStream os = new FileOutputStream(tmp)) {
                        pump(z, os);
                    }
                    w.addStored(name, tmp, dt, ext, ZipAlignWriter.ALIGN_SO);
                    tmp.delete();
                    continue;
                }

                long size = e.getSize();
                if (size > BIG) {
                    File tmp = File.createTempFile("big", null, out.getParentFile());
                    try (OutputStream os = new FileOutputStream(tmp)) {
                        pump(z, os);
                    }
                    w.addStored(name, tmp, dt, ext, 0);
                    tmp.delete();
                } else {
                    byte[] data = readAll(z, BIG);
                    w.addDeflated(name, data, dt, ext, 6);
                }
            }

            if (!mainDone)
                w.addStored("lib/arm64-v8a/" + DEP_NAME, modSo, null, 0644L << 16,
                        ZipAlignWriter.ALIGN_SO);
        }
    }

    // ==================================================================
    //  终检：从成品 APK 里解出主 so，回读 DT_NEEDED
    // ==================================================================
    private static void verify(File apk, String mainSo, Progress cb) throws IOException {
        try (ZipFile zf = new ZipFile(apk)) {
            ZipEntry e = zf.getEntry(mainSo);
            if (e == null) throw new IOException("成品里没有 " + mainSo);
            File tmp = File.createTempFile("chk", ".so", apk.getParentFile());
            try (InputStream in = zf.getInputStream(e);
                 OutputStream os = new FileOutputStream(tmp)) {
                pump(in, os);
            }
            List<String> needed = ElfInjector.readNeeded(tmp);
            tmp.delete();
            if (!needed.contains(DEP_NAME))
                throw new IOException("终检失败: " + needed);

            // 对齐检查
            int bad = 0;
            java.util.Enumeration<? extends ZipEntry> es = zf.entries();
            while (es.hasMoreElements()) {
                ZipEntry en = es.nextElement();
                if (!en.getName().startsWith("lib/arm64-v8a/") || !en.getName().endsWith(".so"))
                    continue;
                if (en.getMethod() != ZipEntry.STORED) bad++;
            }
            if (bad > 0) throw new IOException(bad + " 个 so 不是 STORED");
            cb.on("终检通过: %d 项依赖含 %s / so 全部 STORED", needed.size(), DEP_NAME);
        }
    }

    // ==================================================================
    //  工具
    // ==================================================================
    private static ZipInputStream openZip(Context ctx, Uri uri) throws IOException {
        InputStream in = ctx.getContentResolver().openInputStream(uri);
        if (in == null) throw new IOException("打不开 " + uri);
        return new ZipInputStream(new BufferedInputStream(in, 1 << 20));
    }

    private static void pump(InputStream in, OutputStream os) throws IOException {
        byte[] buf = new byte[1 << 16];
        int n;
        while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
    }

    private static void copyStream(InputStream in, OutputStream os) throws IOException {
        try {
            pump(in, os);
        } finally {
            try { in.close(); } catch (IOException ignore) {}
            try { os.close(); } catch (IOException ignore) {}
        }
    }

    private static byte[] readAll(InputStream in, long cap) throws IOException {
        ByteArrayOutputStream bos = new ByteArrayOutputStream(1 << 16);
        byte[] buf = new byte[1 << 16];
        int n;
        long total = 0;
        while ((n = in.read(buf)) > 0) {
            total += n;
            if (total > cap) throw new IOException("条目超过内存上限");
            bos.write(buf, 0, n);
        }
        return bos.toByteArray();
    }

    private static int countEntries(File apk) throws IOException {
        try (ZipFile zf = new ZipFile(apk)) {
            return zf.size();
        }
    }

    private static int[] toDate(long time) {
        java.util.Calendar c = java.util.Calendar.getInstance();
        if (time > 0) c.setTimeInMillis(time);
        return new int[]{c.get(java.util.Calendar.YEAR), c.get(java.util.Calendar.MONTH) + 1,
                c.get(java.util.Calendar.DAY_OF_MONTH), c.get(java.util.Calendar.HOUR_OF_DAY),
                c.get(java.util.Calendar.MINUTE), c.get(java.util.Calendar.SECOND)};
    }

    /** 目录模式：列出目录下所有 .apk（SAF ACTION_OPEN_DOCUMENT_TREE 用） */
    public static List<Uri> listApks(Context ctx, Uri treeUri) {
        List<Uri> out = new ArrayList<>();
        try {
            android.database.Cursor c = ctx.getContentResolver().query(
                    android.provider.DocumentsContract.buildChildDocumentsUriUsingTree(
                            treeUri, android.provider.DocumentsContract.getTreeDocumentId(treeUri)),
                    new String[]{android.provider.DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                            android.provider.DocumentsContract.Document.COLUMN_DISPLAY_NAME},
                    null, null, null);
            if (c == null) return out;
            while (c.moveToNext()) {
                String id = c.getString(0);
                String name = c.getString(1);
                if (name != null && name.toLowerCase(Locale.ROOT).endsWith(".apk")) {
                    out.add(android.provider.DocumentsContract.buildDocumentUriUsingTree(treeUri, id));
                }
            }
            c.close();
        } catch (Exception ignore) {}
        return out;
    }
}