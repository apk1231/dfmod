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

        addBtn(root, "1. 查找并添加游戏到虚拟空间", v -> addGame());
        addBtn(root, "2. 启动游戏（自动注入模块）", v -> launchGame());
        addBtn(root, "参数设置（游戏内实时生效）", v ->
                startActivity(new Intent(this, SettingsActivity.class)));
        addBtn(root, "请求悬浮窗权限（游戏内菜单用）", v -> askOverlay());
        addBtn(root, "备用：重打包安装模式", v -> {
            Toast.makeText(this, "走旧的 SAF 选 APK 重打包流程", Toast.LENGTH_SHORT).show();
            startActivity(new Intent(this, RepackActivity.class));
        });

        setContentView(root);
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();
    }

    private void refresh() {
        StringBuilder sb = new StringBuilder();
        sb.append("虚拟引擎: ").append(Va.installedCount() >= 0 ? "已加载" : "未加载").append('\n');
        sb.append("虚拟空间内应用数: ").append(Va.installedCount()).append('\n');
        if (gamePkg != null) {
            sb.append("目标游戏: ").append(gamePkg).append('\n');
            sb.append("已加入虚拟空间: ").append(Va.installed(gamePkg) ? "是" : "否");
        } else {
            sb.append("目标游戏: 未找到，点上面第 1 步");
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