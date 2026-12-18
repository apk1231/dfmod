package com.dfmod.injector;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;

/**
 * 免重装注入主界面：
 *   1. 从已安装应用里找三角洲行动（不重装、不动原包）
 *   2. 一键装进虚拟空间（VA 引擎把游戏跑在本 App 的虚拟进程里）
 *   3. 启动时 DfApp 在虚拟进程里直接 System.loadLibrary("dfmod")
 *      —— 模块先于 libUE4.so 存在，游戏一加载主模块就被接管
 */
public class MainActivity extends Activity {

    private static final String[] GAME_HINTS = {"proxima", "delta", "dfc", "garena", "tencent"};
    private TextView status;
    private String gamePkg;
    private String gameApk;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xFF141414);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("DFMod 免重装注入器");
        title.setTextColor(0xFFFFFFFF);
        title.setTextSize(22);
        root.addView(title);

        status = new TextView(this);
        status.setTextColor(0xFF7ECBFF);
        status.setPadding(0, pad, 0, pad);
        root.addView(status);

        addBtn(root, "① 授权所有文件管理权限（免 root 直接访问）", v -> {
            if (AllFilesAccess.granted()) {
                Toast.makeText(this, "已授权", Toast.LENGTH_SHORT).show();
            } else {
                AllFilesAccess.request(this);
            }
        });
        addBtn(root, "② 检测游戏数据目录（直接访问测试）", v -> {
            if (!AllFilesAccess.granted()) {
                status.setText("先做第①步授权");
                return;
            }
            status.setText(AllFilesAccess.listGameDir());
        });
        addBtn(root, "②b 浏览游戏数据目录（读/看/替换文件）", v ->
                startActivity(new Intent(this, GameFilesActivity.class)));
        addBtn(root, "③ 文件注入（需要 root，一次授权）", v -> doFileInject());
        addBtn(root, "④ 推送参数到游戏（免 root，实时生效）", v -> {
            boolean ok = AllFilesAccess.pushCfg(this);
            Toast.makeText(this, ok ? "已推送到游戏外部 files 目录" : "推送失败（先做①②）",
                    Toast.LENGTH_SHORT).show();
        });
        addBtn(root, "⑤ 参数设置", v -> startActivity(new Intent(this, SettingsActivity.class)));
        addBtn(root, "还原（删除注入，恢复原 libUE4.so）", v -> {
            String err = FileInjector.restore();
            Toast.makeText(this, err == null ? "已还原" : err, Toast.LENGTH_SHORT).show();
            refresh();
        });
        addBtn(root, "备用：重打包安装", v ->
                startActivity(new Intent(this, RepackActivity.class)));

        setContentView(root);
    }

    /** 核心：把 libdfmod.so 写进游戏 lib 目录 + 给 libUE4.so 加 DT_NEEDED */
    private void doFileInject() {
        status.setText("正在注入……（首次要等 su 授权弹窗）");
        new Thread(() -> {
            String err = FileInjector.inject(this);
            runOnUiThread(() -> {
                if (err == null) {
                    status.setText("注入完成。\n从桌面正常启动游戏即可，游戏数据、更新、登录全不受影响。\n"
                            + "改参数：参数设置 → 推送参数到游戏");
                } else {
                    status.setText("注入失败: " + err);
                }
            });
        }, "dfmod-fileinj").start();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
    }

    private void refresh() {
        StringBuilder sb = new StringBuilder();
        sb.append("所有文件权限: ").append(AllFilesAccess.granted() ? "已授权 ✓" : "未授权").append('\n');
        sb.append("游戏外部数据目录: ").append(
                AllFilesAccess.gameExtDirExists() ? "可直接访问 ✓" : "未找到/未授权").append('\n');
        boolean root = RootShell.hasRoot();
        sb.append("root: ").append(root ? "已授权 ✓" : "无（免 root 模式）").append('\n');
        if (root) {
            String dir = FileInjector.findGameLibDir();
            sb.append("游戏安装目录: ").append(dir == null ? "未找到" : dir).append('\n');
            sb.append("注入状态: ").append(FileInjector.injected() ? "已注入 ✓" : "未注入");
        } else {
            sb.append("代码注入: 需要 root 或重打包（免 root 只能改游戏外部数据）");
        }
        status.setText(sb.toString());
    }

    private void addGame() {
        if (!findGame()) {
            status.setText("没找到三角洲行动，请确认游戏已安装（原包不动）");
            return;
        }
        boolean ok = Va.install(gameApk);
        Toast.makeText(this, ok ? "已加入虚拟空间" : "加入失败，看 logcat: dfmod/va", Toast.LENGTH_LONG).show();
        refresh();
    }

    private void launchGame() {
        if (gamePkg == null) { findGame(); }
        if (gamePkg == null || !Va.installed(gamePkg)) {
            Toast.makeText(this, "先执行第 1 步", Toast.LENGTH_SHORT).show();
            return;
        }
        DfBridge.available();
        Va.launch(gamePkg);
    }

    private void askOverlay() {
        if (Build.VERSION.SDK_INT >= 23 && !Settings.canDrawOverlays(this)) {
            startActivity(new Intent(Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                    Uri.parse("package:" + getPackageName())));
        } else {
            Toast.makeText(this, "悬浮窗权限已开启", Toast.LENGTH_SHORT).show();
        }
    }

    private boolean findGame() {
        PackageManager pm = getPackageManager();
        for (ApplicationInfo ai : pm.getInstalledApplications(0)) {
            if (ai.packageName.equals(getPackageName())) continue;
            String p = ai.packageName.toLowerCase();
            for (String h : GAME_HINTS) {
                if (p.contains(h)) {
                    gamePkg = ai.packageName;
                    gameApk = ai.sourceDir;
                    // split APK：把第一个 split 也带上（VA 只吃单路径，先记日志）
                    if (ai.splitSourceDirs != null && ai.splitSourceDirs.length > 0) {
                        android.util.Log.i("dfmod/app", "splits: " + ai.splitSourceDirs[0]);
                    }
                    refresh();
                    return true;
                }
            }
        }
        return false;
    }

    private void addBtn(LinearLayout root, String text, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        root.addView(b, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }
}