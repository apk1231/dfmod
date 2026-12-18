#!/usr/bin/env bash
# inject.sh — Linux / macOS / WSL 一键注入
# 用法: ./inject.sh <游戏apk> [--install]
set -e
cd "$(dirname "$0")"

APK="$1"; shift || true
[ -z "$APK" ] && { echo "用法: ./inject.sh <游戏apk> [--install]"; exit 1; }
[ -f "$APK" ] || { echo "找不到 $APK"; exit 1; }

PY=$(command -v python3 || command -v python)
[ -z "$PY" ] && { echo "[x] 需要 Python 3.8+"; exit 1; }

# 模块 so：有就用，没有就编译
SO=$(find . -name libdfmod.so -path '*arm64*' 2>/dev/null | head -1)
if [ -z "$SO" ]; then
    echo "[!] 没找到 libdfmod.so，先编译..."
    if [ -x ./gradlew ]; then
        ./gradlew assembleRelease
    else
        bash tools/build.sh
    fi
    SO=$(find . -name libdfmod.so -path '*arm64*' 2>/dev/null | head -1)
fi
[ -z "$SO" ] && { echo "[x] 编译失败"; exit 1; }
echo "[*] 模块: $SO"

"$PY" tools/onekey.py "$APK" --so "$SO" "$@"
echo
echo "[OK] 完成。输出在 out/ 目录。"
