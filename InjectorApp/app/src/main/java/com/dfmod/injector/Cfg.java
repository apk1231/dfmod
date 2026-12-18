package com.dfmod.injector;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.PrintWriter;
import java.util.LinkedHashMap;
import java.util.Map;

/** dfmod.cfg 读写：纯 key=value 文本，native 侧 cfg.cpp 同格式解析 */
public final class Cfg {
    private Cfg() {}

    public static void load(File f,
                            LinkedHashMap<String, Boolean> bools,
                            LinkedHashMap<String, int[]> sliders) {
        if (!f.exists()) return;
        try (BufferedReader r = new BufferedReader(new FileReader(f))) {
            String line;
            while ((line = r.readLine()) != null) {
                int eq = line.indexOf('=');
                if (eq <= 0) continue;
                String k = line.substring(0, eq).trim();
                String v = line.substring(eq + 1).trim();
                if (bools.containsKey(k)) {
                    bools.put(k, v.equals("1") || v.equalsIgnoreCase("true"));
                } else if (sliders.containsKey(k)) {
                    try { sliders.put(k, new int[]{Integer.parseInt(v),
                            sliders.get(k)[1], sliders.get(k)[2]}); } catch (Exception ignore) {}
                }
            }
        } catch (Exception ignore) {}
    }

    public static void save(File f,
                            LinkedHashMap<String, Boolean> bools,
                            LinkedHashMap<String, int[]> sliders) {
        try (PrintWriter w = new PrintWriter(f)) {
            for (Map.Entry<String, Boolean> e : bools.entrySet())
                w.println(e.getKey() + "=" + (e.getValue() ? "1" : "0"));
            for (Map.Entry<String, int[]> e : sliders.entrySet())
                w.println(e.getKey() + "=" + e.getValue()[0]);
        } catch (Exception ignore) {}
    }
}