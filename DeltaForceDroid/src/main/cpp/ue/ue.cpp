#include "ue.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#define LOGU(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/ue", __VA_ARGS__)

namespace df {

FrameData g_frameA{};
FrameData g_frameB{};
volatile long g_frameIdx = 0;

FrameData* frame_current() { return (g_frameIdx & 1) ? &g_frameA : &g_frameB; }
FrameData* frame_writable() { return (g_frameIdx & 1) ? &g_frameB : &g_frameA; }
void frame_flip() { __atomic_add_fetch(&g_frameIdx, 1, __ATOMIC_SEQ_CST); }

Config g_cfg;
Offsets g_off;
DetectCfg g_detect;

static pthread_t g_thread;
static volatile bool g_run = false;
static bool g_ready = false;

/* =======================================================================
 *  偏移解析
 *  GWorld/GNames/GObjects 在 libUE4.so 里是全局变量，通过特征码定位：
 *  找引用 "/Script/Engine.World" 或引擎初始化代码里的 ADRP+LDR 对。
 *  这里给通用模式；具体版本的 AOB 记录在 tools/OFFSETS.md。
 * ======================================================================= */

static bool resolve_globals() {
    // 模式 1：GWorld 常见于 UGameEngine::Tick / FWorldContext 初始化
    // ADRP X8, #page ; ADD X8, X8, #off ; ... ; STR X0, [X8]
    // 用 "STR X0, [X8]" 前的 ADRP+ADD 定位
    uintptr_t gworld = scan_aob_pattern_module(
        "F9 5F 02 A8 C0 03 5F D6",   // 占位：实际版本特征
        DF_MAIN_SO);
    (void)gworld;

    // 模式 2：直接扫 libUE4.so 的 .data 段找指向 UWorld 的指针链
    // （GWorld -> UWorld* -> OwningGameInstance -> LocalPlayers[0] -> PlayerController）
    // 这条链的验证条件：链尾 PlayerController 的 class 名含 "PlayerController"
    uintptr_t base = module_base(DF_MAIN_SO);
    size_t    size = module_size(DF_MAIN_SO);
    if (!base || !size) return false;

    // 在 .data/.bss 段扫候选指针
    for (size_t i = 0; i < maps_count(); ++i) {
        const MapRange& r = maps_data()[i];
        if (!r.name[0] || !__builtin_strstr(r.name, DF_MAIN_SO)) continue;
        if (r.prot != 6 /*RW*/) continue;

        for (uintptr_t a = r.start; a + 8 <= r.end; a += 8) {
            uintptr_t w = read_ptr(a);
            if (!w || !readable(w, 8)) continue;
            // 验证：w 是 UWorld，其 +OwningGameInstance 是 UGameInstance，
            // 后者 +LocalPlayers 指向数组，数组[0] 是 ULocalPlayer
            uintptr_t gi = read_ptr(w + g_off.World_OwningGameInstance);
            if (!gi || !readable(gi, 8)) continue;
            // UGameInstance 里找 LocalPlayers（TArray<ULocalPlayer*>）
            // 偏移版本相关，这里扫前 0x400 字节找指向可读内存的指针数组
            bool ok = false;
            for (size_t off = 0x30; off < 0x400 && !ok; off += 8) {
                uintptr_t lpArr = read_ptr(gi + off);
                if (!lpArr || !readable(lpArr, 16)) continue;
                uintptr_t lp = read_ptr(lpArr);
                if (!lp || !readable(lp, 8)) continue;
                uintptr_t pc = read_ptr(lp + g_off.Player_PC);
                if (!pc || !readable(pc, 8)) continue;
                uintptr_t pcClass = read_ptr(pc + g_off.ObjectClass);
                if (!pcClass || !readable(pcClass, 8)) continue;
                // 类名在 UClass 的 FName，简化验证：pcClass 指向合法内存即可
                ok = readable(pcClass + 0x10, 8);
                if (ok) {
                    g_off.GWorld = a - base;
                    LOGU("GWorld resolved at +%lx (data scan)", (unsigned long)(a - base));
                    break;
                }
            }
            if (ok) return true;
        }
    }
    return false;
}

bool ue_resolve_offsets() {
    maps_load();
    if (!module_base(DF_MAIN_SO)) {
        LOGU("libUE4.so not loaded yet");
        return false;
    }
    bool ok = resolve_globals();
    LOGU("offsets %s", ok ? "resolved" : "FAILED (fill df_config.h manually)");
    return ok;
}

/* =======================================================================
 *  实体枚举
 * ======================================================================= */

static void read_bones(EntityView& e) {
    // USkeletalMeshComponent -> ComponentSpaceTransforms (TArray<FTransform>)
    // FTransform = FQuat(16) + FVector(12+pad4) + FVector scale(12+pad4) = 0x60
    if (!e.mesh) return;
    uintptr_t comp = read_ptr(e.mesh + g_off.Actor_BoneArray);
    if (!comp) return;
    uintptr_t arr = read_ptr(comp);          // TArray.Data
    int n = read_i32(comp + 8);              // ArrayNum
    if (!arr || n <= 0 || n > 128) return;

    static const int map[B_COUNT] = { 0, 1, 6 /*head*/, 4 /*neck*/,
                                      21, 22, 35, 36, 62, 63 };
    Vec3 wp[B_COUNT];
    for (int i = 0; i < B_COUNT; ++i) {
        int idx = map[i];
        if (idx >= n) { e.scrValid[i] = false; continue; }
        uintptr_t t = arr + (size_t)idx * 0x60 + 0x10;  // 跳过 FQuat
        Vec3 v{};
        if (!mem_read(t, v)) { e.scrValid[i] = false; continue; }
        // ComponentSpace -> 世界：加 Component 的世界位置（近似，忽略旋转）
        // 精确做法是乘 CompToWorld 旋转矩阵；这里读 CompToWorld 的平移分量
        uintptr_t root = read_ptr(e.actor + g_off.Actor_RootComponent);
        Vec3 rootPos{};
        if (root) mem_read(root + g_off.Comp_WorldPos, rootPos);
        wp[i] = v + rootPos;
        e.scrValid[i] = true;
    }
    e.head  = wp[B_HEAD];
    e.chest = wp[B_SPINE];
    e.pelvis= wp[B_PELVIS];
    e.neck  = wp[B_NECK];
    e.lFoot = wp[B_LFOOT];  e.rFoot = wp[B_RFOOT];
    e.lHand = wp[B_LHAND];  e.rHand = wp[B_RHAND];
}

static bool enum_actors(FrameData* f) {
    uintptr_t gworld = read_ptr(module_base(DF_MAIN_SO) + g_off.GWorld);
    if (!gworld) return false;

    uintptr_t level = read_ptr(gworld + g_off.World_Level);
    if (!level) return false;

    uintptr_t arrPtr = read_ptr(level + g_off.Level_Actors);
    int n = read_i32(level + g_off.Level_ActorsNum);
    if (!arrPtr || n <= 0 || n > 4096) return false;

    uintptr_t pc = 0;
    {
        uintptr_t gi = read_ptr(gworld + g_off.World_OwningGameInstance);
        if (!gi) return false;
        for (size_t off = 0x30; off < 0x400; off += 8) {
            uintptr_t lpArr = read_ptr(gi + off);
            if (!lpArr || !readable(lpArr, 16)) continue;
            uintptr_t lp = read_ptr(lpArr);
            if (!lp) continue;
            pc = read_ptr(lp + g_off.Player_PC);
            if (pc) break;
        }
    }
    if (!pc) return false;

    uintptr_t pawn = read_ptr(pc + g_off.PC_Pawn);
    uintptr_t pcm  = read_ptr(pc + g_off.PC_PlayerCameraManager);

    // 相机
    LocalView& lv = f->local;
    lv.controller = pc;
    lv.pawn = pawn;
    lv.teamId = pawn ? read_i32(pawn + g_off.Actor_TeamId)
                     : (pc ? read_i32(pc + g_off.Actor_TeamId) : 0);
    if (pcm) {
        uintptr_t pov = pcm + g_off.Cam_POV;
        mem_read(pov + g_off.Cam_POV_Location, lv.camPos);
        mem_read(pov + g_off.Cam_POV_Rotation, lv.camRot);
        mem_read(pov + g_off.Cam_POV_FOV, lv.fov);
    } else {
        // 无 CameraManager 时用 PC 的 ControlRotation + Pawn 位置
        mem_read(pc + g_off.PC_PlayerControlRotation, lv.camRot);
        if (pawn) {
            uintptr_t root = read_ptr(pawn + g_off.Actor_RootComponent);
            if (root) mem_read(root + g_off.Comp_WorldPos, lv.camPos);
        }
        lv.fov = 90.f;
    }
    lv.aimOrigin = lv.camPos;
    lv.valid = true;

    // 枚举 Actor
    f->entCount = 0;
    for (int i = 0; i < n && f->entCount < 64; ++i) {
        uintptr_t actor = read_ptr(arrPtr + (size_t)i * 8);
        if (!actor || actor == pawn) continue;
        if (!readable(actor, 0x100)) continue;

        // 粗筛：有 Mesh 的才可能是角色
        uintptr_t mesh = read_ptr(actor + g_off.Actor_Mesh);
        if (!mesh || !readable(mesh, 8)) continue;

        EntityView& e = f->ents[f->entCount];
        __builtin_memset(&e, 0, sizeof(e));
        e.actor = actor;
        e.mesh = mesh;
        e.isPlayer = true;   // 简化：有骨骼网格的都当玩家
        e.isAlive = read_u8(actor + g_off.Actor_IsAlive) != 0;
        e.health = read_f32(actor + g_off.Actor_Health);
        e.teamId = read_i32(actor + g_off.Actor_TeamId);
        e.isLocal = (actor == pawn);

        read_bones(e);
        if (!e.scrValid[B_HEAD]) continue;

        e.origin = e.pelvis;
        Vec3 d = e.head - lv.camPos;
        e.distance = len(d) / 100.f;

        ++f->entCount;
        if (f->entCount >= 64) break;
    }
    return f->entCount > 0 || lv.valid;
}

/* =======================================================================
 *  工作线程
 * ======================================================================= */

static void* worker(void*) {
    LOGU("worker start");
    int stall = 0;
    while (g_run) {
        df_cfg_poll();   // 设置界面改的 dfmod.cfg，mtime 变了才重读
        if (!module_base(DF_MAIN_SO)) { sleep_ms(500); continue; }

        if (!g_off.GWorld && !ue_resolve_offsets()) {
            if (++stall > 600) { stall = 0; maps_load(); }
            sleep_ms(500);
            continue;
        }

        FrameData* f = frame_writable();
        if (enum_actors(f)) {
            // 投影到屏幕（渲染线程只读结果）
            project_frame(f);
            f->frameNo++;
            frame_flip();
        }
        sleep_ms(8);   // ~120Hz 数据刷新，渲染层各自按帧率取
    }
    LOGU("worker exit");
    return nullptr;
}

void sleep_ms(int ms) {
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, nullptr);
}

volatile float g_screenW = 0.f;
volatile float g_screenH = 0.f;
float g_vk_extent_w() { return g_screenW; }
float g_vk_extent_h() { return g_screenH; }

/* =======================================================================
 *  屏幕投影
 *  UE4 移动端：用 CameraManager 的 POV（位置 + 旋转 + FOV）做透视投影。
 *  屏幕尺寸从渲染后端拿（g_vk_extent_w/h）。
 * ======================================================================= */

void project_frame(FrameData* f) {
    float w = g_vk_extent_w();
    float h = g_vk_extent_h();
    if (w <= 1.f || h <= 1.f) return;

    const Vec3& cp = f->local.camPos;
    const Rot3& cr = f->local.camRot;
    float pitchR = cr.pitch * 3.14159265358979f / 180.f;
    float yawR   = cr.yaw   * 3.14159265358979f / 180.f;

    // 相机基向量（UE4：X 前，Y 右，Z 上）
    Vec3 fwd{ __builtin_cosf(pitchR) * __builtin_cosf(yawR),
              __builtin_cosf(pitchR) * __builtin_sinf(yawR),
              __builtin_sinf(pitchR) };
    Vec3 right{ __builtin_sinf(yawR), -__builtin_cosf(yawR), 0.f };
    Vec3 up{ -__builtin_sinf(pitchR) * __builtin_cosf(yawR),
             -__builtin_sinf(pitchR) * __builtin_sinf(yawR),
              __builtin_cosf(pitchR) };

    float fovR = f->local.fov * 3.14159265358979f / 180.f;
    float focal = 0.5f * w / __builtin_tanf(fovR * 0.5f);

    auto project = [&](const Vec3& p, Vec2& out, float* radius) -> bool {
        Vec3 d = p - cp;
        float z = dot(d, fwd);
        if (z <= 0.5f) return false;          // 相机后
        float x = dot(d, right);
        float y = dot(d, up);
        out.x = w * 0.5f + (x / z) * focal;
        out.y = h * 0.5f - (y / z) * focal;
        if (radius) *radius = focal / z;      // 1m 半径对应的屏幕像素
        return out.x >= -w && out.x <= w * 2.f && out.y >= -h && out.y <= h * 2.f;
    };

    for (int i = 0; i < f->entCount; ++i) {
        EntityView& e = f->ents[i];
        e.boxValid = false;
        if (!e.scrValid[B_HEAD]) continue;

        float headR = 0;
        if (!project(e.head, e.scr[B_HEAD], &headR)) continue;
        e.headScreenRadius = headR * 0.18f;   // 头部半径约 18cm

        // 投影所有骨骼
        static const int bones[9] = { B_PELVIS, B_SPINE, B_NECK, B_HEAD,
                                      B_LSHOULDER, B_RSHOULDER,
                                      B_LHAND, B_RHAND, B_LFOOT };
        (void)bones;
        project(e.chest,  e.scr[B_SPINE],  nullptr);
        project(e.pelvis, e.scr[B_PELVIS], nullptr);
        project(e.neck,   e.scr[B_NECK],   nullptr);
        project(e.lHand,  e.scr[B_LHAND],  nullptr);
        project(e.rHand,  e.scr[B_RHAND],  nullptr);
        project(e.lFoot,  e.scr[B_LFOOT],  nullptr);
        project(e.rFoot,  e.scr[B_RFOOT],  nullptr);

        // 包围盒：脚底到头顶
        Vec2 top, bot;
        if (project(e.head, top, nullptr) && project(e.lFoot, bot, nullptr)) {
            float height = bot.y - top.y;
            if (height > 4.f) {
                float width = height * 0.42f;
                e.boxMin = { top.x - width * 0.5f, top.y };
                e.boxMax = { top.x + width * 0.5f, bot.y };
                e.boxValid = true;
            }
        }
    }
}

void ue_worker_start() {
    if (g_run) return;
    g_run = true;
    maps_load();
    pthread_create(&g_thread, nullptr, worker, nullptr);
}

void ue_worker_stop() { g_run = false; }

bool ue_ready() { return g_off.GWorld != 0; }

} // namespace df
