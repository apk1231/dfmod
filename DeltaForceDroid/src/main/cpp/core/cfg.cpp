// dfmod.cfg 热加载：key=value 文本，设置界面改完立刻生效
#include "df_config.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace df {

static char g_cfgPath[256];
static long g_lastMtime = -1;

static void apply(const char* k, float v) {
    Config& c = g_cfg;
    // 数值项统一按“百分之一单位”存储（Java 滑条写 value*100），这里还原
    if      (!strcmp(k, "masterEnabled"))      c.masterEnabled = v > 0.5f;
    else if (!strcmp(k, "esp.enabled"))        c.esp.enabled = v > 0.5f;
    else if (!strcmp(k, "esp.box"))            c.esp.box = v > 0.5f;
    else if (!strcmp(k, "esp.skeleton"))       c.esp.skeleton = v > 0.5f;
    else if (!strcmp(k, "esp.headDot"))        c.esp.headDot = v > 0.5f;
    else if (!strcmp(k, "esp.distance"))       c.esp.distance = v > 0.5f;
    else if (!strcmp(k, "esp.health"))         c.esp.health = v > 0.5f;
    else if (!strcmp(k, "esp.name"))           c.esp.name = v > 0.5f;
    else if (!strcmp(k, "esp.lines"))          c.esp.lines = v > 0.5f;
    else if (!strcmp(k, "aim.enabled"))        c.aim.enabled = v > 0.5f;
    else if (!strcmp(k, "aim.sticky"))         c.aim.sticky = v > 0.5f;
    else if (!strcmp(k, "aim.triggerBot"))     c.aim.triggerBot = v;
    else if (!strcmp(k, "rcs.enabled"))        c.rcs.enabled = v > 0.5f;
    else if (!strcmp(k, "misc.speedHack"))     c.misc.speedHack = v > 0.5f;
    else if (!strcmp(k, "misc.noRecoilAnim"))  c.misc.noRecoilAnim = v > 0.5f;
    else if (!strcmp(k, "misc.infiniteAmmo"))  c.misc.infiniteAmmo = v > 0.5f;
    else if (!strcmp(k, "esp.maxDist"))        c.esp.maxDist = v / 100.0f;
    else if (!strcmp(k, "esp.lineThickness"))  c.esp.lineThickness = v / 100.0f;
    else if (!strcmp(k, "aim.fov"))            c.aim.fov = v / 100.0f;
    else if (!strcmp(k, "aim.smoothing"))      c.aim.smoothing = v / 100.0f;
    else if (!strcmp(k, "aim.maxDist"))        c.aim.maxDist = v / 100.0f;
    else if (!strcmp(k, "rcs.vertical"))       c.rcs.vertical = v / 100.0f;
    else if (!strcmp(k, "rcs.horizontal"))     c.rcs.horizontal = v / 100.0f;
    else if (!strcmp(k, "rcs.startShot"))      c.rcs.startShot = (int)(v / 100.0f);
    else if (!strcmp(k, "misc.speedMul"))      c.misc.speedMul = v / 100.0f;
}

void df_cfg_set_path(const char* path) {
    if (!path || !*path) return;
    __builtin_strncpy(g_cfgPath, path, sizeof(g_cfgPath) - 1);
    g_lastMtime = -1;          // 强制首轮加载
    df_cfg_poll();
}

/* 文件注入模式下模块跑在游戏进程里，没有 Java 桥告诉它路径：
   按候选顺序探测（注入器会把 dfmod.cfg 写进游戏自己的 files 目录）。 */
static const char* kCandidates[] = {
    "/data/data/" DF_PKG "/files/dfmod.cfg",
    "/data/user/0/" DF_PKG "/files/dfmod.cfg",
    "/sdcard/Android/data/" DF_PKG "/files/dfmod.cfg",
    "/storage/emulated/0/Android/data/" DF_PKG "/files/dfmod.cfg",
};

static void pick_path() {
    struct stat st;
    if (g_cfgPath[0] && stat(g_cfgPath, &st) == 0) return;   // 显式路径可用
    for (const char* p : kCandidates) {
        if (stat(p, &st) == 0) {
            __builtin_strncpy(g_cfgPath, p, sizeof(g_cfgPath) - 1);
            g_lastMtime = -1;
            return;
        }
    }
}

void df_cfg_poll() {
    pick_path();
    if (!g_cfgPath[0]) return;
    struct stat st;
    if (stat(g_cfgPath, &st) != 0) return;
    if ((long)st.st_mtime == g_lastMtime) return;   // 没变就不动
    g_lastMtime = (long)st.st_mtime;

    FILE* f = fopen(g_cfgPath, "r");
    if (!f) return;
    char line[192];
    while (fgets(line, sizeof(line), f)) {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = line;
        while (*k == ' ' || *k == '\t') ++k;
        float v = (float)atof(eq + 1);
        apply(k, v);
    }
    fclose(f);
    __atomic_add_fetch(&g_cfg.revision, 1, __ATOMIC_SEQ_CST);   // 渲染/逻辑线程据此刷新
}

} // namespace df