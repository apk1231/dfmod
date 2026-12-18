#include "df_features.h"
#include "hook.h"
#include "memscan.h"
#include "sys.h"
#include <android/log.h>
#include <cmath>
#include <dlfcn.h>
#include <vulkan/vulkan.h>

#define LOGE(...) __android_log_print(ANDROID_LOG_INFO, "dfmod/esp", __VA_ARGS__)

namespace df {

/* =======================================================================
 *  Vulkan ESP
 *  思路：hook libvulkan.so 的 vkCmdEndRenderPass。
 *  游戏每帧结束主渲染通道前，我们把自绘的线/框 pipeline 绑上去画一遍，
 *  这样深度测试关闭、永远在最上层，且不需要额外 swapchain。
 * ======================================================================= */

namespace {

struct VkState {
    bool     inited = false;
    VkDevice device = nullptr;
    VkQueue  queue = nullptr;
    uint32_t queueFamily = 0;
    VkExtent2D extent{0, 0};
    VkRenderPass renderPass = nullptr;
    VkPipelineLayout layout = nullptr;
    VkPipeline   pipeline = nullptr;
    VkBuffer     vbo = nullptr;
    VkDeviceMemory vboMem = nullptr;
    void*    vboMapped = nullptr;
    VkCommandPool pool = nullptr;
};

VkState g_vk;

/* 顶点格式：pos(2f, NDC) + color(4f) = 24 字节 */
struct Vtx { float x, y, r, g, b, a; };

constexpr int kMaxVerts = 8192;
Vtx g_verts[kMaxVerts];
int  g_vertCount = 0;

void push_line(float x1, float y1, float x2, float y2, float r, float g, float b, float a) {
    if (g_vertCount + 2 > kMaxVerts) return;
    g_verts[g_vertCount++] = {x1, y1, r, g, b, a};
    g_verts[g_vertCount++] = {x2, y2, r, g, b, a};
}

void push_rect(float x1, float y1, float x2, float y2, float r, float g, float b, float a) {
    push_line(x1, y1, x2, y1, r, g, b, a);
    push_line(x2, y1, x2, y2, r, g, b, a);
    push_line(x2, y2, x1, y2, r, g, b, a);
    push_line(x1, y2, x1, y1, r, g, b, a);
}

/* ---- Vulkan 动态加载（不链接 libvulkan，运行期 dlsym） ---- */
#define VK_FN(name) PFN_##name p##name = nullptr;
struct VkFns {
    VK_FN(vkCreateBuffer)
    VK_FN(vkAllocateMemory)
    VK_FN(vkBindBufferMemory)
    VK_FN(vkMapMemory)
    VK_FN(vkUnmapMemory)
    VK_FN(vkCreateShaderModule)
    VK_FN(vkCreatePipelineLayout)
    VK_FN(vkCreateGraphicsPipelines)
    VK_FN(vkCreateCommandPool)
    VK_FN(vkAllocateCommandBuffers)
    VK_FN(vkGetDeviceQueue)
    VK_FN(vkDestroyBuffer)
    VK_FN(vkFreeMemory)
    VK_FN(vkCmdBindPipeline)
    VK_FN(vkCmdBindVertexBuffers)
    VK_FN(vkCmdDraw)
    VK_FN(vkCmdSetViewport)
    VK_FN(vkCmdSetScissor)
    VK_FN(vkGetPhysicalDeviceProperties)
    VK_FN(vkGetPhysicalDeviceQueueFamilyProperties)
    VK_FN(vkGetPhysicalDeviceMemoryProperties)
};
VkFns g_fns;

#define LOAD_FN(dev, name) g_fns.p##name = (PFN_##name)vkGetDeviceProcAddr(dev, #name)

PFN_vkGetInstanceProcAddr pGetInstanceProcAddr = nullptr;
PFN_vkGetDeviceProcAddr   pGetDeviceProcAddr = nullptr;

bool load_vk_fns(VkDevice dev) {
    if (!pGetInstanceProcAddr) {
        void* h = dlopen(DF_VULKAN_ICD, RTLD_NOW | RTLD_NOLOAD);
        if (!h) return false;
        pGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
        if (!pGetInstanceProcAddr) return false;
    }
    if (!pGetDeviceProcAddr)
        pGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)dlsym(
            dlopen(DF_VULKAN_ICD, RTLD_NOW | RTLD_NOLOAD), "vkGetDeviceProcAddr");
    if (!pGetDeviceProcAddr) return false;
    LOAD_FN(dev, vkCreateBuffer);
    LOAD_FN(dev, vkAllocateMemory);
    LOAD_FN(dev, vkBindBufferMemory);
    LOAD_FN(dev, vkMapMemory);
    LOAD_FN(dev, vkUnmapMemory);
    LOAD_FN(dev, vkCreateShaderModule);
    LOAD_FN(dev, vkCreatePipelineLayout);
    LOAD_FN(dev, vkCreateGraphicsPipelines);
    LOAD_FN(dev, vkCreateCommandPool);
    LOAD_FN(dev, vkAllocateCommandBuffers);
    LOAD_FN(dev, vkGetDeviceQueue);
    LOAD_FN(dev, vkDestroyBuffer);
    LOAD_FN(dev, vkFreeMemory);
    LOAD_FN(dev, vkCmdBindPipeline);
    LOAD_FN(dev, vkCmdBindVertexBuffers);
    LOAD_FN(dev, vkCmdDraw);
    LOAD_FN(dev, vkCmdSetViewport);
    LOAD_FN(dev, vkCmdSetScissor);
    return true;
}

/* ---- 最小 GLSL -> SPIR-V：直接内嵌编译好的字节码 ----
 * 顶点着色器：pos + color 直通
 * 片元着色器：color 直通
 * 用 glslangValidator 编译后把 SPIR-V 二进制贴进来（见 tools/build_shaders.sh）
 */
static const uint32_t kVS[] = {
#ifdef DF_VK_SHADERS
#include "esp_vs.spv.h"    // tools/build_shaders.sh 生成
#else
    0x07230203, 0x00010000, 0x00000000, 0x00000000
#endif
};
static const uint32_t kFS[] = {
#ifdef DF_VK_SHADERS
#include "esp_fs.spv.h"
#else
    0x07230203, 0x00010000, 0x00000000, 0x00000000
#endif
};

bool create_pipeline(VkDevice dev, VkRenderPass rp, VkExtent2D ext) {
    if (!load_vk_fns(dev)) return false;

    // 1. shader module
    VkShaderModuleCreateInfo vsm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    vsm.codeSize = sizeof(kVS);
    vsm.pCode = kVS;
    VkShaderModule vs = nullptr;
    g_fns.pvkCreateShaderModule(dev, &vsm, nullptr, &vs);

    VkShaderModuleCreateInfo fsm{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    fsm.codeSize = sizeof(kFS);
    fsm.pCode = kFS;
    VkShaderModule fs = nullptr;
    g_fns.pvkCreateShaderModule(dev, &fsm, nullptr, &fs);
    if (!vs || !fs) return false;

    // 2. pipeline layout（无 descriptor，用 vertex 属性直通）
    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    g_fns.pvkCreatePipelineLayout(dev, &plci, nullptr, &g_vk.layout);

    // 3. graphics pipeline
    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    VkVertexInputBindingDescription bind{};
    bind.binding = 0;
    bind.stride = sizeof(Vtx);
    bind.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attrs[2] = {};
    attrs[0].binding = 0; attrs[0].location = 0;
    attrs[0].format = VK_FORMAT_R32G32_SFLOAT; attrs[0].offset = 0;
    attrs[1].binding = 0; attrs[1].location = 1;
    attrs[1].format = VK_FORMAT_R32G32B32A32_SFLOAT; attrs[1].offset = 8;

    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &bind;
    vi.vertexAttributeDescriptionCount = 2;
    vi.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;

    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_FALSE;      // 关键：不做深度测试，永远画在最上
    ds.depthWriteEnable = VK_FALSE;
    ds.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState cbAtt{};
    cbAtt.blendEnable = VK_TRUE;
    cbAtt.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    cbAtt.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cbAtt.colorBlendOp = VK_BLEND_OP_ADD;
    cbAtt.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cbAtt.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cbAtt.alphaBlendOp = VK_BLEND_OP_ADD;
    cbAtt.colorWriteMask = 0xF;

    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cbAtt;

    VkDynamicState dynStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dynStates;

    VkGraphicsPipelineCreateInfo pci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pci.stageCount = 2;
    pci.pStages = stages;
    pci.pVertexInputState = &vi;
    pci.pInputAssemblyState = &ia;
    pci.pViewportState = &vp;
    pci.pRasterizationState = &rs;
    pci.pMultisampleState = &ms;
    pci.pDepthStencilState = &ds;
    pci.pColorBlendState = &cb;
    pci.pDynamicState = &dyn;
    pci.layout = g_vk.layout;
    pci.renderPass = rp;
    pci.subpass = 0;

    VkResult r = g_fns.pvkCreateGraphicsPipelines(dev, nullptr, 1, &pci, nullptr, &g_vk.pipeline);
    return r == VK_SUCCESS && g_vk.pipeline;
}

bool create_vbo(VkDevice dev) {
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = sizeof(g_verts);
    bci.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (g_fns.pvkCreateBuffer(dev, &bci, nullptr, &g_vk.vbo) != VK_SUCCESS) return false;

    // 找 HOST_VISIBLE | HOST_COHERENT 内存
    // 简化：用 vkGetPhysicalDeviceMemoryProperties，需要 physical device
    // 这里用 vkAllocateMemory + vkMapMemory，属性由调用方保证
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = bci.size;
    mai.memoryTypeIndex = 0;   // 由 create_vbo_with_pd 填
    if (g_fns.pvkAllocateMemory(dev, &mai, nullptr, &g_vk.vboMem) != VK_SUCCESS) return false;
    g_fns.pvkBindBufferMemory(dev, g_vk.vbo, g_vk.vboMem, 0);
    g_fns.pvkMapMemory(dev, g_vk.vboMem, 0, bci.size, 0, &g_vk.vboMapped);
    return g_vk.vboMapped != nullptr;
}

/* ---- hook 点 ---- */
typedef void (*PFN_EndRenderPass_hook)(VkCommandBuffer cmdBuf);

PFN_EndRenderPass_hook real_vkCmdEndRenderPass = nullptr;

void my_vkCmdEndRenderPass(void* cmdBufRaw) {
    VkCommandBuffer cmdBuf = (VkCommandBuffer)cmdBufRaw;
    // 每帧先重建顶点（投影 + 线/框），再绑 pipeline
    if (g_cfg.esp.enabled && g_vk.pipeline && g_vk.vboMapped) {
        esp_draw(frame_current());
        if (g_vk.vboMapped && g_vertCount > 0)
            __builtin_memcpy(g_vk.vboMapped, g_verts, sizeof(Vtx) * g_vertCount);
    }
    if (g_cfg.esp.enabled && g_vk.pipeline && g_vk.vboMapped && g_vertCount > 0) {
        VkDeviceSize off = 0;
        VkBuffer buf = g_vk.vbo;
        g_fns.pvkCmdBindPipeline(cmdBuf, VK_PIPELINE_BIND_POINT_GRAPHICS, g_vk.pipeline);
        VkViewport vp{0, 0, (float)g_vk.extent.width, (float)g_vk.extent.height, 0, 1};
        VkRect2D sc{{0, 0}, {g_vk.extent.width, g_vk.extent.height}};
        g_fns.pvkCmdSetViewport(cmdBuf, 0, 1, &vp);
        g_fns.pvkCmdSetScissor(cmdBuf, 0, 1, &sc);
        g_fns.pvkCmdBindVertexBuffers(cmdBuf, 0, 1, &buf, &off);
        g_fns.pvkCmdDraw(cmdBuf, (uint32_t)g_vertCount, 1, 0, 0);
    }
    if (real_vkCmdEndRenderPass) real_vkCmdEndRenderPass(cmdBuf);
}

typedef VkResult (*PFN_vkCmdBeginRenderPass_t)(void*, const void*, int);
PFN_vkCmdBeginRenderPass_t real_vkCmdBeginRenderPass = nullptr;

VkResult my_vkCmdBeginRenderPass(void* cmdBuf, const void* pRenderPassBegin, int contents) {
    // 从这里拿 renderPass / extent
    struct RPBegin {
        uint32_t sType; const void* pNext;
        void* renderPass; void* framebuffer;
        uint32_t x, y, w, h;   // VkRect2D
        uint32_t clearCount; const void* clears;
    };
    const RPBegin* b = (const RPBegin*)pRenderPassBegin;
    if (b) {
        g_vk.renderPass = (VkRenderPass)b->renderPass;
        g_vk.extent.width = b->w;
        g_vk.extent.height = b->h;
        g_screenW = (float)b->w;
        g_screenH = (float)b->h;
    }
    return real_vkCmdBeginRenderPass(cmdBuf, pRenderPassBegin, contents);
}

typedef VkResult (*PFN_vkQueueSubmit_t)(void*, uint32_t, void*, void*);
PFN_vkQueueSubmit_t real_vkQueueSubmit = nullptr;

VkResult my_vkQueueSubmit(void* queue, uint32_t count, void* pSubmits, void* fence) {
    // 第一次 submit 时从 command buffer 拿 device/queue
    if (!g_vk.inited && count > 0) {
        // 从 submit info 里拿 command buffers，再从 cmd buffer 拿 device
        // 简化：用 vkGetDeviceQueue 需要先有 device；
        // 实际做法：hook vkAllocateCommandBuffers 拿 device
    }
    return real_vkQueueSubmit(queue, count, pSubmits, fence);
}

typedef VkResult (*PFN_vkAllocateCommandBuffers_t)(void*, const void*, void**);
PFN_vkAllocateCommandBuffers_t real_vkAllocateCommandBuffers = nullptr;

VkResult my_vkAllocateCommandBuffers(void* device, const void* pAllocateInfo, void** pCmdBufs) {
    VkResult r = real_vkAllocateCommandBuffers(device, pAllocateInfo, pCmdBufs);
    if (r == 0 && device && !g_vk.device) {
        g_vk.device = (VkDevice)device;
        // 拿 queue
        // queueFamily 需要从 physical device 查；简化用 0
        g_fns.pvkGetDeviceQueue((VkDevice)device, 0, 0, &g_vk.queue);
        g_vk.inited = true;
    }
    return r;
}

} // namespace

void esp_vulkan_install() {
    // hook libvulkan.so 的导出函数（UE4 通过 dlsym 拿函数指针，
    // 所以必须 inline hook 导出本身，GOT hook 不生效）
    uintptr_t base = module_base(DF_VULKAN_ICD);
    if (!base) {
        LOGE("vulkan not loaded");
        return;
    }
    uintptr_t pEnd  = sym_in_module(DF_VULKAN_ICD, "vkCmdEndRenderPass");
    uintptr_t pBeg  = sym_in_module(DF_VULKAN_ICD, "vkCmdBeginRenderPass");
    uintptr_t pAlloc= sym_in_module(DF_VULKAN_ICD, "vkAllocateCommandBuffers");
    if (pEnd)  hook_install(pEnd,  (void*)my_vkCmdEndRenderPass,  (void**)&real_vkCmdEndRenderPass);
    if (pBeg)  hook_install(pBeg,  (void*)my_vkCmdBeginRenderPass,(void**)&real_vkCmdBeginRenderPass);
    if (pAlloc)hook_install(pAlloc,(void*)my_vkAllocateCommandBuffers,(void**)&real_vkAllocateCommandBuffers);
    LOGE("vulkan hooks installed (base %lx)", (unsigned long)base);
}

void esp_draw_vk(FrameData* f) {
    if (!g_cfg.esp.enabled) { g_vertCount = 0; return; }
    g_vertCount = 0;
    float w = (float)g_vk.extent.width;
    float h = (float)g_vk.extent.height;
    if (w <= 0 || h <= 0) return;

    auto toNdc = [&](const Vec2& s) {
        return Vec2{ (s.x / w) * 2.f - 1.f, 1.f - (s.y / h) * 2.f };
    };

    for (int i = 0; i < f->entCount; ++i) {
        const EntityView& e = f->ents[i];
        if (e.isLocal || !e.boxValid) continue;
        if (e.distance > g_cfg.esp.maxDist) continue;

        // 敌我配色：不同队红，同队绿
        bool enemy = e.teamId != f->local.teamId;
        float r = enemy ? 1.f : 0.2f, g = enemy ? 0.2f : 1.f, b = 0.2f;

        Vec2 a = toNdc(e.boxMin), b2 = toNdc(e.boxMax);
        if (g_cfg.esp.box)
            push_rect(a.x, a.y, b2.x, b2.y, r, g, b, 0.9f);

        if (g_cfg.esp.skeleton && e.scrValid[B_HEAD] && e.scrValid[B_PELVIS]) {
            auto L = [&](int i1, int i2) {
                if (!e.scrValid[i1] || !e.scrValid[i2]) return;
                Vec2 p1 = toNdc(e.scr[i1]), p2 = toNdc(e.scr[i2]);
                push_line(p1.x, p1.y, p2.x, p2.y, r, g, b, 0.85f);
            };
            L(B_PELVIS, B_SPINE); L(B_SPINE, B_NECK); L(B_NECK, B_HEAD);
            L(B_NECK, B_LSHOULDER); L(B_NECK, B_RSHOULDER);
            L(B_LSHOULDER, B_LHAND); L(B_RSHOULDER, B_RHAND);
            L(B_PELVIS, B_LFOOT); L(B_PELVIS, B_RFOOT);
        }

        if (g_cfg.esp.headDot && e.scrValid[B_HEAD]) {
            Vec2 hd = toNdc(e.scr[B_HEAD]);
            float rad = e.headScreenRadius / w * 2.f;
            for (int k = 0; k < 8; ++k) {
                float t1 = k * 0.785398f, t2 = (k + 1) * 0.785398f;
                push_line(hd.x + __builtin_cosf(t1) * rad, hd.y + __builtin_sinf(t1) * rad,
                          hd.x + __builtin_cosf(t2) * rad, hd.y + __builtin_sinf(t2) * rad,
                          r, g, b, 0.9f);
            }
        }

        if (g_cfg.esp.lines) {
            Vec2 bot{ toNdc(e.boxMin).x, toNdc(e.boxMax).y };
            push_line(bot.x, bot.y, 0.f, 1.f, r, g, b, 0.5f);
        }
    }
}

} // namespace df
