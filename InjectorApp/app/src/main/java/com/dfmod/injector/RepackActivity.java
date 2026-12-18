package com.dfmod.injector;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;

/**
 * 旧流程保留：SAF 选 APK → ELF 注入 → 重签名 → 安装。
 * 现在主界面默认走免重装的虚拟空间模式，这里作为兜底。
 */
public class RepackActivity extends Activity implements Injector.Progress {

    private static final int PICK_APK = 41;
    private TextView log;
    private Uri apkUri;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xFF141414);
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("重打包模式（兜底）");
        title.setTextColor(0xFFFFFFFF);
        title.setTextSize(20);
        root.addView(title);

        log = new TextView(this);
        log.setTextColor(0xFF9E9E9E);
        log.setPadding(0, pad, 0, pad);
        root.addView(log, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        addBtn(root, "选游戏 APK", v ->
                startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_APK));
        addBtn(root, "注入 + 签名 + 安装", v -> doInject());

        setContentView(root);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null || data.getData() == null) return;
        if (requestCode == PICK_APK) apkUri = data.getData();
        log.setText("apk=" + apkUri);
    }

    private void doInject() {
        if (apkUri == null) { log.setText("先选 APK"); return; }
        new Thread(() -> {
            try {
                File out = Injector.run(this, apkUri, this);
                runOnUiThread(() -> on("完成: %s", out));
                Installer.install(this, out);
            } catch (Exception e) {
                runOnUiThread(() -> on("失败: %s", e));
            }
        }, "dfmod-repack").start();
    }

    @Override
    public void on(String fmt, Object... args) {
        runOnUiThread(() -> log.append(String.format(fmt + "\n", args)));
    }

    private void addBtn(LinearLayout root, String text, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        root.addView(b, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }
}