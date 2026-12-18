package com.dfmod.injector;

import android.app.Activity;
import android.graphics.Color;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

import java.io.File;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * 参数设置界面。所有开关/滑条直接写 dfmod.cfg（key=value），
 * native 侧 df_cfg_poll() 每秒重读一次，游戏内立刻生效，无需重启。
 */
public class SettingsActivity extends Activity {

    private final LinkedHashMap<String, Boolean> bools = new LinkedHashMap<>();
    private final LinkedHashMap<String, int[]> sliders = new LinkedHashMap<>(); // key -> {value, min*100, max*100}
    private File cfgFile;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        cfgFile = new File(getFilesDir(), "dfmod.cfg");
        Cfg.load(cfgFile, bools, sliders);
        buildUi();
    }

    private void buildUi() {
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.parseColor("#141414"));
        int pad = (int) (16 * getResources().getDisplayMetrics().density);
        root.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("DFMod 参数设置");
        title.setTextColor(Color.WHITE);
        title.setTextSize(22);
        root.addView(title);

        addSection(root, "总开关");
        addSwitch(root, "masterEnabled", "模块总开关");
        addSection(root, "透视 ESP");
        addSwitch(root, "esp.enabled", "ESP 开关");
        addSwitch(root, "esp.box", "方框");
        addSwitch(root, "esp.skeleton", "骨骼");
        addSwitch(root, "esp.headDot", "头部准点");
        addSwitch(root, "esp.distance", "距离");
        addSwitch(root, "esp.health", "血条");
        addSwitch(root, "esp.name", "名字");
        addSwitch(root, "esp.lines", "底部引线");
        addSlider(root, "esp.maxDist", "ESP 最大距离 (米)", 5000, 60000, 500);
        addSlider(root, "esp.lineThickness", "线条粗细 (像素)", 50, 400, 10);

        addSection(root, "自瞄");
        addSwitch(root, "aim.enabled", "自瞄开关");
        addSwitch(root, "aim.sticky", "锁定目标");
        addSwitch(root, "aim.triggerBot", "自动开火");
        addSlider(root, "aim.fov", "自瞄范围 (像素)", 2000, 30000, 500);
        addSlider(root, "aim.smoothing", "平滑度 (越大越慢)", 100, 2000, 50);
        addSlider(root, "aim.maxDist", "自瞄最大距离 (米)", 5000, 50000, 500);

        addSection(root, "压枪");
        addSwitch(root, "rcs.enabled", "压枪开关");
        addSlider(root, "rcs.vertical", "纵向补偿", 10, 200, 5);
        addSlider(root, "rcs.horizontal", "横向补偿", 5, 150, 5);
        addSlider(root, "rcs.startShot", "第几发开始压", 100, 1000, 100);

        addSection(root, "杂项");
        addSwitch(root, "misc.speedHack", "加速");
        addSlider(root, "misc.speedMul", "速度倍率", 10, 300, 5);
        addSwitch(root, "misc.noRecoilAnim", "无后坐动画");
        addSwitch(root, "misc.infiniteAmmo", "无限弹药");

        Button save = new Button(this);
        save.setText("保存并推送到游戏（实时生效）");
        save.setOnClickListener(v -> {
            Cfg.save(cfgFile, bools, sliders);
            // 免 root 优先：所有文件权限直接写游戏外部 files 目录
            boolean ok = AllFilesAccess.granted() && AllFilesAccess.pushCfg(this);
            if (!ok) ok = FileInjector.writeCfg(this);   // 退到 root 通道
            android.widget.Toast.makeText(this,
                    ok ? "已推送，游戏内 1 秒内生效" : "已保存本地（未推送：先授权所有文件）",
                    android.widget.Toast.LENGTH_LONG).show();
            finish();
        });
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = pad * 2;
        root.addView(save, lp);

        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(root);
        setContentView(scroll);
    }

    private void addSection(LinearLayout root, String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(Color.parseColor("#7ecbff"));
        tv.setTextSize(16);
        int pad = (int) (8 * getResources().getDisplayMetrics().density);
        tv.setPadding(0, pad, 0, pad / 2);
        root.addView(tv);
    }

    private void addSwitch(LinearLayout root, String key, String label) {
        Switch sw = new Switch(this);
        sw.setText(label);
        sw.setTextColor(Color.WHITE);
        sw.setChecked(bools.containsKey(key) ? bools.get(key) : false);
        sw.setOnCheckedChangeListener((b, v) -> { bools.put(key, v); Cfg.save(cfgFile, bools, sliders); });
        root.addView(sw);
    }

    private void addSlider(LinearLayout root, String key, String label, int min, int max, int step) {
        TextView tv = new TextView(this);
        tv.setTextColor(Color.WHITE);
        int cur = sliders.containsKey(key) ? sliders.get(key)[0] : min;
        tv.setText(label + ": " + (cur / 100.0f));
        SeekBar sb = new SeekBar(this);
        sb.setMax((max - min) / step);
        sb.setProgress((cur - min) / step);
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                int v = min + p * step;
                tv.setText(label + ": " + (v / 100.0f));
                sliders.put(key, new int[]{v, min, max});
            }
            @Override public void onStartTrackingTouch(SeekBar s) {}
            @Override public void onStopTrackingTouch(SeekBar s) {
                Cfg.save(cfgFile, bools, sliders);
            }
        });
        root.addView(tv);
        root.addView(sb);
    }
}