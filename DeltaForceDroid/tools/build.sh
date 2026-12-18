#!/usr/bin/env bash
# build.sh — 不用 gradle，直接用 NDK 编译 libdfmod.so
# 用法: bash tools/build.sh [NDK路径]
set -e
cd "$(dirname "$0")/.."

NDK="${1:-${ANDROID_NDK_HOME:-$HOME/AppData/Local/Android/Sdk/ndk/26.3.11579264}}"
[ -d "$NDK" ] || { echo "[x] 找不到 NDK，用法: bash tools/build.sh /path/to/ndk"; exit 1; }

TOOLCHAIN="$NDK/toolchains/llvm/prebuilt"
case "$(uname -s)" in
    Linux*)  HOST=linux-x86_64 ;;
    Darwin*) HOST=darwin-x86_64 ;;
    MINGW*|MSYS*|CYGWIN*) HOST=windows-x86_64 ;;
    *) HOST=linux-x86_64 ;;
esac
CC="$TOOLCHAIN/$HOST/bin/aarch64-linux-android26-clang"
CXX="$TOOLCHAIN/$HOST/bin/aarch64-linux-android26-clang++"
[ -f "$CC.exe" ] && CC="$CC.exe" && CXX="$CXX.exe"
[ -f "$CC" ] || { echo "[x] 找不到 $CC"; exit 1; }

OUT=out
mkdir -p "$OUT"
SRC=src/main/cpp
INC=$SRC/include

# glslangValidator 有就生成 SPIR-V 头（启用 Vulkan ESP）
if command -v glslangValidator >/dev/null 2>&1; then
    bash tools/build_shaders.sh
    VKDEF="-DDF_VK_SHADERS=1"
fi

SRCS=$(find $SRC -name '*.cpp' | tr '\n' ' ')

echo "[*] 编译 libdfmod.so ..."
"$CXX" -shared -o "$OUT/libdfmod.so" $SRCS \
    -I"$INC" \
    -std=gnu++20 \
    -O2 -fvisibility=hidden -fno-exceptions -fno-rtti \
    -fno-unwind-tables -fno-asynchronous-unwind-tables \
    -fomit-frame-pointer -ffunction-sections -fdata-sections -fno-ident \
    -DNDEBUG $VKDEF \
    -Wl,--gc-sections -Wl,--build-id=none -Wl,-s \
    -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384 -Wl,--no-soname \
    -Wl,--version-script=$SRC/dfmod.map \
    -llog -lEGL -lGLESv2 -landroid

echo "[✓] $OUT/libdfmod.so  ($(stat -c%s "$OUT/libdfmod.so" 2>/dev/null || stat -f%z "$OUT/libdfmod.so") 字节)"
