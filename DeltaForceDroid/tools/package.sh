#!/usr/bin/env bash
# package.sh — 一条龙：编译模块 so -> 打进注入器 App -> 出成品 APK
# 用法: bash tools/package.sh [NDK路径] [SDK路径]
set -e
cd "$(dirname "$0")/.."

NDK="${1:-${ANDROID_NDK_HOME:-$HOME/AppData/Local/Android/Sdk/ndk/26.3.11579264}}"
SDK="${2:-${ANDROID_HOME:-$HOME/AppData/Local/Android/Sdk}}"

echo "=== [1/3] 编译 libdfmod.so ==="
bash tools/build.sh "$NDK"
[ -f out/libdfmod.so ] || { echo "[x] out/libdfmod.so 没生成"; exit 1; }
ls -la out/libdfmod.so

echo
echo "=== [2/3] 构建注入器 APK ==="
cd ../InjectorApp
if [ -x ./gradlew ]; then
    ./gradlew assembleRelease --no-daemon
else
    gradle assembleRelease --no-daemon
fi

APK=$(find app/build/outputs/apk/release -name '*.apk' | head -1)
[ -f "$APK" ] || { echo "[x] 注入器 APK 没生成"; exit 1; }

echo
echo "=== [3/3] 给注入器自身签名（debug key） ==="
KS=../DeltaForceDroid/debug.keystore
[ -f "$KS" ] || keytool -genkeypair -v -keystore "$KS" -alias dfmod \
    -keyalg RSA -keysize 2048 -validity 10000 \
    -storepass dfmod -keypass dfmod -dname "CN=dfmod" >/dev/null

APKSIGNER=$(ls "$SDK"/build-tools/*/apksigner 2>/dev/null | tail -1)
if [ -n "$APKSIGNER" ]; then
    "$APKSIGNER" sign --ks "$KS" --ks-pass pass:dfmod --key-pass pass:dfmod \
        --v1-signing-enabled true --v2-signing-enabled true "$APK"
    echo "[✓] 已签名"
else
    echo "[!] 没找到 apksigner，产物未签名（仅 Android Studio 调试可直接跑）"
fi

echo
echo "成品: InjectorApp/$APK"
echo "传到手机: adb install -r $APK"
