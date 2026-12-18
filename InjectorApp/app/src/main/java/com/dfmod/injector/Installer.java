package com.dfmod.injector;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;
import android.net.Uri;
import android.os.Build;
import android.provider.Settings;

import java.io.File;
import java.io.FileInputStream;
import java.io.OutputStream;

/**
 * 拉起系统安装器。
 *
 * 两条路：
 *  1) PackageInstaller 会话（推荐，能拿到安装结果回调）
 *  2) Intent.ACTION_VIEW + FileProvider（老系统兜底）
 *
 * 需要 REQUEST_INSTALL_PACKAGES 权限，首次要引导用户去设置里开。
 */
public final class Installer {

    public static final int REQ_INSTALL = 0x1001;
    public static final String ACTION_RESULT = "com.dfmod.injector.INSTALL_RESULT";

    private Installer() {}

    public static boolean canInstall(Context ctx) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            return ctx.getPackageManager().canRequestPackageInstalls();
        }
        return true;
    }

    /** 引导用户打开"安装未知应用"开关 */
    public static void requestPermission(Activity act) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Intent i = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + act.getPackageName()));
            act.startActivity(i);
        }
    }

    /** PackageInstaller 会话安装 */
    public static void install(Activity act, File apk) throws Exception {
        PackageInstaller pi = act.getPackageManager().getPackageInstaller();

        PackageInstaller.SessionParams p = new PackageInstaller.SessionParams(
                PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        p.setAppPackageName(null);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            p.setRequireUserAction(PackageInstaller.SessionParams.USER_ACTION_REQUIRED);
        }

        int sid = pi.createSession(p);
        try (PackageInstaller.Session session = pi.openSession(sid)) {
            try (OutputStream os = session.openWrite("base.apk", 0, apk.length());
                 FileInputStream in = new FileInputStream(apk)) {
                byte[] buf = new byte[1 << 20];
                int n;
                while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
                session.fsync(os);
            }
            Intent cb = new Intent(ACTION_RESULT).setPackage(act.getPackageName());
            PendingIntent pi2 = PendingIntent.getBroadcast(act, sid, cb,
                    PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_MUTABLE);
            session.commit(pi2.getIntentSender());
        }
    }

    /** 兜底：直接 ACTION_VIEW（部分 ROM 的 PackageInstaller 会话会失败） */
    public static void installViaIntent(Activity act, File apk) {
        Intent i = new Intent(Intent.ACTION_VIEW);
        i.setDataAndType(Uri.fromFile(apk), "application/vnd.android.package-archive");
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        act.startActivity(i);
    }
}