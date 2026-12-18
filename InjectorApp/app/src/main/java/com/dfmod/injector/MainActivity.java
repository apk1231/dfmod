package com.dfmod.injector;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.Button;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.List;

/**
 * 主界面：SAF 选 APK/目录 → 注入 → 安装。
 *
 * 文件直读：ACTION_OPEN_DOCUMENT 选单个 APK；
 * ACTION_OPEN_DOCUMENT_TREE 选目录后自动列出里面所有 .apk 让用户挑。
 * 两者都不需要存储权限。
 */
public class MainActivity extends Activity {

    private static final int REQ_APK = 1;
    private static final int REQ_DIR = 2;
    private static final int REQ_SO = 3;

    private TextView tvTarget;
    private TextView tvLog;
    private ProgressBar progress;
    private Button btnRun;
    private Button btnInstall;

    private Uri pickedApk;
    private File product;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final StringBuilder log = new StringBuilder();

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        setContentView(R.layout.activity_main);

        tvTarget = findViewById(R.id.tvTarget);
        tvLog = findViewById(R.id.tvLog);
        progress = findViewById(R.id.progress);
        btnRun = findViewById(R.id.btnRun);
        btnInstall = findViewById(R.id.btnInstall);

        findViewById(R.id.btnPickFile).setOnClickListener(v -> pickFile());
        findViewById(R.id.btnPickDir).setOnClickListener(v -> pickDir());
        findViewById(R.id.btnPickSo).setOnClickListener(v -> pickSo());
        btnRun.setOnClickListener(v -> run());
        btnInstall.setOnClickListener(v -> install());

        // 从文件管理器"分享/打开"进来
        Intent in = getIntent();
        if (in != null && in.getData() != null
                && Intent.ACTION_VIEW.equals(in.getAction())) {
            setTarget(in.getData());
        }
        logLine("就绪。内置模块: " + moduleSoInfo());
    }

    // ==================================================================
    //  SAF
    // ==================================================================
    private void pickFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/vnd.android.package-archive");
        i.addFlags(Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        startActivityForResult(i, REQ_APK);
    }

    private void pickDir() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        startActivityForResult(i, REQ_DIR);
    }

    private void pickSo() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, REQ_SO);
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (res != RESULT_OK || data == null || data.getData() == null) return;

        if (req == REQ_APK) {
            setTarget(data.getData());
        } else if (req == REQ_DIR) {
            List<Uri> apks = Injector.listApks(this, data.getData());
            if (apks.isEmpty()) {
                toast("目录里没有 .apk");
                return;
            }
            String[] names = new String[apks.size()];
            for (int i = 0; i < apks.size(); i++) {
                names[i] = lastSeg(apks.get(i));
            }
            new android.app.AlertDialog.Builder(this)
                    .setTitle("选择 APK")
                    .setItems(names, (d, w) -> setTarget(apks.get(w)))
                    .show();
        } else if (req == REQ_SO) {
            saveModuleSo(data.getData());
        }
    }

    private void setTarget(Uri uri) {
        pickedApk = uri;
        try {
            getContentResolver().takePersistableUriPermission(uri,
                    Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } catch (Exception ignore) {}
        tvTarget.setText("目标: " + lastSeg(uri));
        btnRun.setEnabled(true);
    }

    private void saveModuleSo(Uri uri) {
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream os = new FileOutputStream(new File(getFilesDir(), "libdfmod.so"))) {
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) os.write(buf, 0, n);
            toast("模块已替换: " + moduleSoInfo());
            logLine("模块 so 已更新");
        } catch (Exception e) {
            toast("保存失败: " + e.getMessage());
        }
    }

    private String moduleSoInfo() {
        try (InputStream in = getAssets().open("libdfmod.so")) {
            long size = in.available();
            File user = new File(getFilesDir(), "libdfmod.so");
            if (user.isFile()) size = user.length();
            return String.format("%,d 字节%s", size, user.isFile() ? " (用户替换)" : " (内置)");
        } catch (Exception e) {
            return "未找到（先在模块工程跑 tools/build.sh）";
        }
    }

    // ==================================================================
    //  注入 + 安装
    // ==================================================================
    private void run() {
        if (pickedApk == null) return;
        if (!Installer.canInstall(this)) {
            Installer.requestPermission(this);
            return;
        }
        progress.setVisibility(View.VISIBLE);
        btnRun.setEnabled(false);
        logLine("── 开始注入 ──");

        new Thread(() -> {
            try {
                product = Injector.run(this, pickedApk, (fmt, args) ->
                        logLine(String.format(java.util.Locale.ROOT, fmt, args)));
                ui.post(() -> {
                    progress.setVisibility(View.GONE);
                    btnRun.setEnabled(true);
                    btnInstall.setEnabled(true);
                    logLine("── 注入完成，可以安装 ──");
                    install();
                });
            } catch (Exception e) {
                ui.post(() -> {
                    progress.setVisibility(View.GONE);
                    btnRun.setEnabled(true);
                    logLine("✗ 失败: " + e);
                });
            }
        }, "injector").start();
    }

    private void install() {
        if (product == null || !product.isFile()) return;
        if (!Installer.canInstall(this)) {
            Installer.requestPermission(this);
            return;
        }
        try {
            Installer.install(this, product);
            logLine("已提交系统安装器，请在弹窗里确认");
        } catch (Exception e) {
            logLine("PackageInstaller 失败(" + e.getMessage() + ")，改用 ACTION_VIEW");
            Installer.installViaIntent(this, product);
        }
    }

    // ==================================================================
    //  安装结果回调
    // ==================================================================
    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        if (i != null && i.getData() != null
                && Intent.ACTION_VIEW.equals(i.getAction())) {
            setTarget(i.getData());
        }
    }

    // ==================================================================
    //  日志
    // ==================================================================
    private void logLine(String s) {
        ui.post(() -> {
            log.append(s).append('\n');
            if (log.length() > 32 * 1024) log.delete(0, log.length() - 32 * 1024);
            tvLog.setText(log.toString());
        });
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_SHORT).show();
    }

    private static String lastSeg(Uri u) {
        String s = u.getLastPathSegment();
        return s == null ? u.toString() : s;
    }
}