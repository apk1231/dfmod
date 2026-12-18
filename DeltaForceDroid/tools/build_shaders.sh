#!/usr/bin/env bash
# 生成 Vulkan ESP 的 SPIR-V 头文件（esp_vs.spv.h / esp_fs.spv.h）
# 用法：bash tools/build_shaders.sh
set -e
cd "$(dirname "$0")/.."

V=src/main/cpp/shaders
O=src/main/cpp/include

glslangValidator -V --target-env vulkan1.1 -o /tmp/esp.vert.spv "$V/esp.vert"
glslangValidator -V --target-env vulkan1.1 -o /tmp/esp.frag.spv "$V/esp.frag"

xxd -i /tmp/esp.vert.spv | sed 's/unsigned int/const uint32_t/; s/unsigned int.*len.*//' > "$O/esp_vs.spv.h"
xxd -i /tmp/esp.frag.spv | sed 's/unsigned int/const uint32_t/; s/unsigned int.*len.*//' > "$O/esp_fs.spv.h"

echo "SPIR-V headers written to $O"
