#pragma once
#include "ue.h"

namespace df {

/* ---- ESP ---- */
void esp_vulkan_install();   // hook vkCmdEndRenderPass，在游戏渲染通道内画
void esp_gl_install();       // hook eglSwapBuffers，GL 路径兜底
void esp_draw_vk(FrameData* f);
void esp_draw_gl(FrameData* f);
void esp_draw(FrameData* f); // 派发：按当前后端选路

float g_vk_extent_w();
float g_vk_extent_h();

/* ---- 自瞄 ---- */
void aimbot_tick(FrameData* f);   // 工作线程调用，写旋转
Vec2 aimbot_get_delta();
void apply_rotation(FrameData* f, Vec2 d);

/* ---- 压枪 ---- */
void recoil_tick(FrameData* f);
void recoil_hook_install();

/* ---- 杂项 ---- */
void misc_tick(FrameData* f);     // 加速/烟雾剔除
void misc_install_hooks();

/* ---- 悬浮菜单 ---- */
void menu_init(void* activity);   // JNI 侧调用，传 Activity
void menu_toggle();
void menu_tick();
void menu_boot(void* vm);         // 启动悬浮菜单：等游戏 Activity 出现后挂上去

} // namespace df
