package com.dfmod.injector;

import android.app.Activity;
import android.os.Bundle;
import android.os.Environment;
import android.text.method.ScrollingMovementMethod;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.util.Arrays;
import java.util.Comparator;

/**
 * 免 root 直接访问游戏数据目录：MANAGE_EXTERNAL_STORAGE 授予后，
 * 用普通 java.io.File 就能读写 /sdcard/Android/data/<游戏>/ 整棵树。
 * 这里给一个可用的浏览/查看/替换界面。
 */
public class GameFilesActivity extends Activity {

    private File cur;
    private TextView head;
    private LinearLayout list;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xFF141414);
        int pad = (int) (12 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        head = new TextView(this);
        head.setTextColor(0xFF7ECBFF);
        head.setTextSize(13);
        root.addView(head);

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.addView(btn("返回上级", v -> { if (cur.getParentFile() != null) go(cur.getParentFile()); }));
        bar.addView(btn("游戏根目录", v -> go(new File(AllFilesAccess.GAME_EXT))));
        bar.addView(btn("files", v -> go(new File(AllFilesAccess.GAME_EXT_FILES))));
        root.addView(bar);

        list = new LinearLayout(this);
        list.setOrientation(LinearLayout.VERTICAL);
        ScrollView sc = new ScrollView(this);
        sc.addView(list);
        root.addView(sc, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        TextView preview = new TextView(this);
        preview.setTextColor(0xFFB0B0B0);
        preview.setTextSize(11);
        preview.setMaxLines(8);
        preview.setMovementMethod(new ScrollingMovementMethod());
        root.addView(preview, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, (int)(160*getResources().getDisplayMetrics().density)));
        this.preview = preview;

        setContentView(root);

        if (!AllFilesAccess.granted()) {
            Toast.makeText(this, "先在主界面授权所有文件", Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        File start = new File(AllFilesAccess.GAME_EXT);
        go(start.isDirectory() ? start : Environment.getExternalStorageDirectory());
    }

    private TextView preview;

    private void go(File dir) {
        cur = dir;
        head.setText("📁 " + dir.getAbsolutePath() + (dir.canWrite() ? "  (可写)" : "  (只读)"));
        list.removeAllViews();
        File[] kids = dir.listFiles();
        if (kids == null) {
            addRow("[不可访问]", null, false);
            return;
        }
        Arrays.sort(kids, (a, b) -> {
            if (a.isDirectory() != b.isDirectory()) return a.isDirectory() ? -1 : 1;
            return a.getName().compareToIgnoreCase(b.getName());
        });
        for (File f : kids) {
            String label = (f.isDirectory() ? "[D] " : "[F] ") + f.getName()
                    + (f.isFile() ? "  " + (f.length() / 1024) + "KB" : "");
            addRow(label, f, f.isDirectory());
        }
    }

    private void addRow(String label, final File f, boolean dir) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(dir ? 0xFFFFFFFF : 0xFFB8E0B8);
        b.setTextSize(13);
        b.setGravity(android.view.Gravity.START | android.view.Gravity.CENTER_VERTICAL);
        if (f != null) {
            b.setOnClickListener(v -> {
                if (f.isDirectory()) go(f);
                else previewFile(f);
            });
            b.setOnLongClickListener(v -> {
                Toast.makeText(this, f.getAbsolutePath(), Toast.LENGTH_LONG).show();
                return true;
            });
        }
        list.addView(b, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    /** 文本类文件直接看内容；二进制显示头部 hex */
    private void previewFile(File f) {
        try {
            byte[] buf = new byte[(int) Math.min(f.length(), 4096)];
            java.io.FileInputStream in = new java.io.FileInputStream(f);
            int n = in.read(buf);
            in.close();
            boolean text = true;
            for (int i = 0; i < n; ++i) {
                byte c = buf[i];
                if (c == 0) { text = false; break; }
                if (c < 0x09 || (c > 0x0D && c < 0x20)) { text = false; break; }
            }
            if (text) {
                preview.setText(new String(buf, 0, Math.max(n, 0), "UTF-8"));
            } else {
                StringBuilder sb = new StringBuilder("HEX: ");
                for (int i = 0; i < Math.min(n, 128); ++i)
                    sb.append(String.format("%02x ", buf[i]));
                preview.setText(sb);
            }
        } catch (Throwable t) {
            preview.setText("读取失败: " + t);
        }
    }

    private Button btn(String text, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextSize(12);
        b.setOnClickListener(l);
        return b;
    }
}