#include "df_features.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <cmath>
#include <linux/input.h>
#include <fcntl.h>
#include <unistd.h>

#define LOGB(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/aim", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  自瞄
 *  免 root 下没有 root 权限注入 uinput，所以走两条路：
 *    1) 写 /dev/input/eventX（游戏进程内打开自己的输入设备，通常可行）
 *    2) hook 游戏的输入处理函数，直接改 PlayerController 的
 *       ControlRotation（最稳，不依赖输入设备权限）
 *  默认走 2。
 * ======================================================================= */

namespace {

Vec2 g_delta{0, 0};   // 本帧要施加的旋转增量（度）
Vec2 g_lastDelta{0, 0};

int g_targetIdx = -1;
uint64_t g_targetFrame = 0;

float deg2rad(float d) { return d * 3.14159265358979f / 180.f; }
float rad2deg(float r) { return r * 180.f / 3.14159265358979f; }

/* 目标选择：屏幕距离最近 + FOV 内 + 可见 */
int pick_target(FrameData* f) {
    if (!f->local.valid) return -1;
    int best = -1;
    float bestScore = 1e9f;
    float cx = g_vk_extent_w() * 0.5f, cy = g_vk_extent_h() * 0.5f;

    for (int i = 0; i < f->entCount; ++i) {
        const EntityView& e = f->ents[i];
        if (e.isLocal || !e.scrValid[B_HEAD]) continue;
        if (e.distance > g_cfg.aim.maxDist) continue;
        if (g_cfg.aim.ignoreDowned && !e.isAlive) continue;
        if (e.teamId == f->local.teamId) continue;

        // FOV 圆内才考虑
        float dx = e.scr[B_HEAD].x - cx;
        float dy = e.scr[B_HEAD].y - cy;
        float d = __builtin_sqrtf(dx * dx + dy * dy);
        if (d > g_cfg.aim.fov) continue;

        // 可见性：简化用距离 + 是否有骨骼（真实实现调 LineTrace）
        float score = d;
        if (g_cfg.aim.sticky && i == g_targetIdx) score *= 0.6f;   // 粘滞
        if (score < bestScore) { bestScore = score; best = i; }
    }
    return best;
}

/* 把目标骨骼位置转成需要的 yaw/pitch 增量 */
Vec2 solve_delta(FrameData* f, const EntityView& e, int bone) {
    if (!f->local.valid) return {0, 0};
    Vec3 target{};
    switch (bone) {
        case 0: target = e.pelvis; break;
        case 1: target = e.chest;  break;
        case 2: target = e.head;   break;
        case 3: target = e.neck;   break;
        default: target = e.head;
    }
    Vec3 d = target - f->local.camPos;
    float dist = len(d);
    if (dist < 1.f) return {0, 0};

    // 期望 yaw/pitch（UE4 坐标系：X 前，Y 右，Z 上）
    float wantYaw   = rad2deg(__builtin_atan2f(d.y, d.x));
    float wantPitch = rad2deg(__builtin_atan2f(d.z, __builtin_sqrtf(d.x * d.x + d.y * d.y)));

    float curYaw = f->local.camRot.yaw;
    float curPitch = f->local.camRot.pitch;

    float dyaw = wantYaw - curYaw;
    float dpitch = wantPitch - curPitch;
    while (dyaw > 180.f) dyaw -= 360.f;
    while (dyaw < -180.f) dyaw += 360.f;

    // 平滑：按距离比例，越近越快
    float s = g_cfg.aim.smoothing;
    if (s < 1.f) s = 1.f;
    return { dyaw / s, dpitch / s };
}

/* 把旋转增量写进 PlayerController 的 ControlRotation（UE4 移动端通用路径） */
void apply_rotation_impl(FrameData* f, Vec2 d) {
    if (!f->local.controller) return;
    uintptr_t pc = f->local.controller;
    uintptr_t rotAddr = pc + g_off.PC_PlayerControlRotation;
    Rot3 r{};
    if (!mem_read(rotAddr, r)) return;
    r.yaw += d.x;
    r.pitch += d.y;
    // 限幅
    if (r.pitch > 89.f) r.pitch = 89.f;
    if (r.pitch < -89.f) r.pitch = -89.f;
    mem_write(rotAddr, r);
}

} // namespace

void apply_rotation(FrameData* f, Vec2 d) { apply_rotation_impl(f, d); }

float g_vk_extent_w();
float g_vk_extent_h();

Vec2 aimbot_get_delta() { return g_delta; }

void aimbot_tick(FrameData* f) {
    g_delta = {0, 0};
    if (!g_cfg.aim.enabled || !f->local.valid) return;

    // 粘滞目标失效检测
    if (g_targetIdx >= 0) {
        const EntityView& e = f->ents[g_targetIdx];
        if (g_targetFrame + 30 < f->frameNo || !e.isAlive ||
            e.distance > g_cfg.aim.maxDist * 1.2f)
            g_targetIdx = -1;
    }

    int t = pick_target(f);
    if (t < 0) { g_targetIdx = -1; return; }
    g_targetIdx = t;
    g_targetFrame = f->frameNo;

    Vec2 d = solve_delta(f, f->ents[t], g_cfg.aim.bone);
    // 死区：已经足够准就不再动
    if (__builtin_fabsf(d.x) < g_cfg.aim.deadzone * 0.01f) d.x = 0;
    if (__builtin_fabsf(d.y) < g_cfg.aim.deadzone * 0.01f) d.y = 0;

    g_delta = d;
    apply_rotation_impl(f, d);
}

/* 压枪的每帧补偿在 recoil.cpp 里实现（recoil_tick） */

} // namespace df
