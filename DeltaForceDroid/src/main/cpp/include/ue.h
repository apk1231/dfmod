#pragma once
#include <cstdint>
#include <cstddef>
#include "df_config.h"

namespace df {

/* UE4 数据视图（每帧刷新一次，工作线程填充） */
struct Vec3 { float x, y, z; };
struct Vec2 { float x, y; };

inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline float len2(Vec3 a) { return dot(a, a); }
inline float len(Vec3 a) { float l2 = len2(a); return l2 > 0 ? __builtin_sqrtf(l2) : 0.f; }
inline Vec3 norm(Vec3 a) { float l = len(a); return l > 0 ? a * (1.f / l) : Vec3{0, 0, 0}; }

struct Rot3 { float pitch, yaw, roll; };

struct Bone {
    Vec3 pos;        // 世界坐标
    bool valid;
};

struct EntityView {
    uintptr_t actor;
    uintptr_t mesh;
    char     name[64];
    Vec3     head, chest, pelvis, lFoot, rFoot, lHand, rHand, neck;
    Vec3     origin;
    float    health, maxHealth;
    int      teamId;
    bool     isAlive;
    bool     isLocal;
    bool     isPlayer;
    float    distance;      // 米（除以 100）
    // 屏幕投影（工作线程算好，渲染线程直接用）
    Vec2     scr[16];
    bool     scrValid[16];
    Vec2     boxMin, boxMax;
    bool     boxValid;
    float    headScreenRadius;
};

struct LocalView {
    uintptr_t controller;
    uintptr_t pawn;
    Vec3     camPos;
    Rot3     camRot;
    float    fov;
    int      teamId;
    bool     valid;
    // 武器状态（压枪用）
    float    lastShotTime;
    int      shotIndex;
    bool     firing;
    Vec3     aimOrigin;      // 枪口/相机
};

/* 每帧数据快照（双缓冲，渲染线程读 A/B） */
struct FrameData {
    EntityView ents[64];
    int        entCount;
    LocalView  local;
    uint64_t   frameNo;
};

extern FrameData g_frameA;
extern FrameData g_frameB;
extern volatile long g_frameIdx;   // 0=A 1=B，写入方翻转

FrameData* frame_current();        // 渲染线程取最新快照
FrameData* frame_writable();       // 工作线程取写入缓冲
void       frame_flip();

/* 屏幕投影：把 FrameData 里每个实体的骨骼投到 scr[] / boxMin/boxMax */
void project_frame(FrameData* f);

/* 屏幕尺寸（渲染后端写入，投影/菜单读取） */
extern volatile float g_screenW;
extern volatile float g_screenH;
float g_vk_extent_w();
float g_vk_extent_h();

void sleep_ms(int ms);

/* UE4 解析主循环（工作线程） */
void ue_worker_start();
void ue_worker_stop();
bool ue_ready();

/* 偏移解析：先查 g_off，失败则模式扫描兜底 */
bool ue_resolve_offsets();

/* W2S：世界到屏幕。返回 false 表示在屏幕外/相机后 */
bool world_to_screen(const Vec3& world, const Vec3& camPos, const Rot3& camRot,
                     float fov, Vec2& out, float* outRadius = nullptr);

/* 骨骼索引（UE4 标准人形骨架） */
enum BoneIdx {
    B_PELVIS = 0, B_SPINE, B_HEAD, B_NECK,
    B_LSHOULDER, B_RSHOULDER, B_LHAND, B_RHAND, B_LFOOT, B_RFOOT,
    B_COUNT
};

} // namespace df
