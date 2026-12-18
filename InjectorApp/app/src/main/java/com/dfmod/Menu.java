package com.dfmod;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.graphics.PixelFormat;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;

import java.util.LinkedHashMap;
import java.util.Map;

/**
 * 游戏内悬浮菜单。运行在游戏自己的进程里（免重装 = 同进程），
 * 用游戏的 WindowManager 加 overlay，所有开关直接写 native g_cfg。
 */
public final class Menu {

    static {
        try { System.loadLibrary("dfmod"); } catch (Throwable ignore) {}
    }

    private static WindowManager wm;
    private static View handle;
    private static LinearLayout panel;
    private static boolean panelShown;

    private Menu() {}

    /* ---- native 桥（对应 ui/menu.cpp 的 Java_com_dfmod_Menu_*） ---- */
    public static native void nativeSetMaster(boolean v);
    public static native void nativeSetEsp(int what, boolean v);
    public static native void nativeSetEspDist(float v);
    public static native void nativeSetAim(int what, boolean v);
    public static native void nativeSetAimFov(float v);
    public static native void nativeSetAimSmooth(float v);
    public static native void nativeSetAimBone(int v);
    public static native void nativeSetRcs(boolean v);
    public static native void nativeSetRcsVertical(float v);
    public static native void nativeSetMisc(int what, boolean v);
    public static native void nativeSetSpeed(float v);
    public static native int nativeGetStatus(float[] out);

    public static void show(Activity activity) {
        if (activity == null || wm != null) return;
        wm = (WindowManager) activity.getSystemService(Context.WINDOW_SERVICE);
        if (wm == null) return;

        handle = makeHandle(activity);
        panel = makePanel(activity);
        panelShown = false;
        panel.setVisibility(View.GONE);

        wm.addView(handle, overlayParams(60, 260, 150, 150));
        wm.addView(panel, overlayParams(150, 260, 900, 1100));
    }

    private static WindowManager.LayoutParams overlayParams(int w, int h, int x, int y) {
        WindowManager.LayoutParams p = new WindowManager.LayoutParams();
        p.width = w;
        p.height = h;
        p.x = x;
        p.y = y;
        p.format = PixelFormat.TRANSLUCENT;
        p.type = WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY;
        p.flags = WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                | WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS;
        p.gravity = Gravity.START | Gravity.TOP;
        return p;
    }

    private static View makeHandle(final Activity act) {
        Button b = new Button(act);
        b.setText("⚙");
        b.setTextColor(Color.WHITE);
        b.setBackgroundColor(0xCC1B5E20);
        b.setAllCaps(false);
        drag(b);
        b.setOnClickListener(v -> {
            panelShown = !panelShown;
            panel.setVisibility(panelShown ? View.VISIBLE : View.GONE);
        });
        return b;
    }

    /** 拖动悬浮按钮 */
    private static void drag(final View v) {
        v.setOnTouchListener(new View.OnTouchListener() {
            float dx, dy; int sx, sy; boolean moved;
            @Override public boolean onTouch(View view, MotionEvent e) {
                WindowManager.LayoutParams p = (WindowManager.LayoutParams) view.getLayoutParams();
                switch (e.getAction()) {
                    case MotionEvent.ACTION_DOWN:
                        dx = e.getRawX(); dy = e.getRawY();
                        sx = p.x; sy = p.y; moved = false; return true;
                    case MotionEvent.ACTION_MOVE: {
                        float mx = e.getRawX() - dx, my = e.getRawY() - dy;
                        if (Math.abs(mx) + Math.abs(my) > 12) moved = true;
                        p.x = sx + (int) mx; p.y = sy + (int) my;
                        wm.updateViewLayout(view, p);
                        return true;
                    }
                    case MotionEvent.ACTION_UP:
                        return moved;   // 移动过就吃掉点击，没移动则交给 onClick
                }
                return false;
            }
        });
    }

    private static LinearLayout makePanel(Activity act) {
        LinearLayout root = new LinearLayout(act);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(0xE6101010);
        int pad = dp(act, 10);
        root.setPadding(pad, pad, pad, pad);

        TextView t = new TextView(act);
        t.setText("DFMod 菜单");
        t.setTextColor(Color.WHITE);
        t.setTextSize(16);
        root.addView(t);

        root.addView(sw(act, "总开关", true, Menu::nativeSetMaster));

        root.addView(sec(act, "ESP"));
        root.addView(sw(act, "ESP", true, v -> Menu.nativeSetEsp(0, v)));
        root.addView(sw(act, "方框", true, v -> Menu.nativeSetEsp(1, v)));
        root.addView(sw(act, "骨骼", true, v -> Menu.nativeSetEsp(2, v)));
        root.addView(sw(act, "头点", true, v -> Menu.nativeSetEsp(3, v)));
        root.addView(sw(act, "距离", true, v -> Menu.nativeSetEsp(4, v)));
        root.addView(sw(act, "血条", true, v -> Menu.nativeSetEsp(5, v)));
        root.addView(sw(act, "引线", false, v -> Menu.nativeSetEsp(6, v)));
        root.addView(sl(act, "ESP距离", 50, 600, 350, Menu::nativeSetEspDist));

        root.addView(sec(act, "自瞄"));
        root.addView(sw(act, "自瞄", false, v -> Menu.nativeSetAim(0, v)));
        root.addView(sw(act, "仅可见", true, v -> Menu.nativeSetAim(1, v)));
        root.addView(sw(act, "锁定", true, v -> Menu.nativeSetAim(2, v)));
        root.addView(sl(act, "FOV", 2, 300, 14, Menu::nativeSetAimFov));
        root.addView(sl(act, "平滑", 1, 200, 8, Menu::nativeSetAimSmooth));
        root.addView(sl(act, "骨骼", 0, 3, 2, v -> Menu.nativeSetAimBone((int) v)));

        root.addView(sec(act, "压枪"));
        root.addView(sw(act, "压枪", false, Menu::nativeSetRcs));
        root.addView(sl(act, "纵向", 0, 200, 100, Menu::nativeSetRcsVertical));

        root.addView(sec(act, "杂项"));
        root.addView(sw(act, "加速", false, v -> Menu.nativeSetMisc(0, v)));
        root.addView(sw(act, "无后坐动画", false, v -> Menu.nativeSetMisc(1, v)));
        root.addView(sw(act, "无限弹药", false, v -> Menu.nativeSetMisc(2, v)));
        root.addView(sw(act, "烟雾透视", false, v -> Menu.nativeSetMisc(3, v)));
        root.addView(sl(act, "速度倍率", 10, 300, 170, Menu::nativeSetSpeed));

        return root;
    }

    private static TextView sec(Activity act, String s) {
        TextView tv = new TextView(act);
        tv.setText(s);
        tv.setTextColor(0xFF7ECBFF);
        tv.setTextSize(13);
        return tv;
    }

    private static Switch sw(Activity act, String label, boolean def, final Setter s) {
        Switch sw = new Switch(act);
        sw.setText(label);
        sw.setTextColor(Color.WHITE);
        sw.setTextSize(13);
        sw.setChecked(def);
        sw.setOnCheckedChangeListener((b, v) -> s.set(v));
        return sw;
    }

    private static View sl(Activity act, String label, int min, int max, int def, final FloatSetter s) {
        LinearLayout row = new LinearLayout(act);
        row.setOrientation(LinearLayout.HORIZONTAL);
        TextView tv = new TextView(act);
        tv.setTextColor(Color.WHITE);
        tv.setTextSize(12);
        tv.setText(label + " " + (def / 10.0f));
        SeekBar sb = new SeekBar(act);
        sb.setMax(max - min);
        sb.setProgress(def - min);
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int p, boolean fromUser) {
                float v = (min + p);
                tv.setText(label + " " + (v / 10.0f));
                s.set(v / 10.0f);
            }
            @Override public void onStartTrackingTouch(SeekBar b) {}
            @Override public void onStopTrackingTouch(SeekBar b) {}
        });
        row.addView(tv, new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(sb, new LinearLayout.LayoutParams(0,
                LinearLayout.LayoutParams.WRAP_CONTENT, 1.4f));
        return row;
    }

    private static int dp(Activity act, float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v,
                act.getResources().getDisplayMetrics());
    }

    interface Setter { void set(boolean v); }
    interface FloatSetter { void set(float v); }

    /** 状态轮询：实体数 / 本地有效 / 屏幕尺寸 */
    public static Map<String, Float> status() {
        float[] buf = new float[6];
        LinkedHashMap<String, Float> m = new LinkedHashMap<>();
        int n = nativeGetStatus(buf);
        if (n >= 6) {
            m.put("entities", buf[0]);
            m.put("localValid", buf[1]);
            m.put("aim", buf[2]);
            m.put("esp", buf[3]);
            m.put("screenW", buf[4]);
            m.put("screenH", buf[5]);
        }
        return m;
    }
}