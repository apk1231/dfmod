#!/usr/bin/env bash
# 重打包注入：把 libdfmod.so 塞进三角洲行动 APK 并加进 libUE4.so 依赖
# 用法：bash loader/repack.sh <原apk> <输出apk>
set -e

SRC="$1"
OUT="$2"
[ -z "$SRC" ] || [ -z "$OUT" ] && { echo "usage: $0 <src.apk> <out.apk>"; exit 1; }

WORK=$(mktemp -d)
SO=$(ls -1 app/build/intermediates/cmake/release/obj/arm64-v8a/libdfmod.so 2>/dev/null \
  || find . -name libdfmod.so -path '*arm64*' | head -1)
[ -f "$SO" ] || { echo "libdfmod.so not found, build first: ./gradlew assembleRelease"; exit 1; }

echo "[1/6] unpack"
apktool d -f -o "$WORK/apk" "$SRC" >/dev/null

echo "[2/6] inject so"
mkdir -p "$WORK/apk/lib/arm64-v8a"
cp "$SO" "$WORK/apk/lib/arm64-v8a/libdfmod.so"

echo "[3/6] patch libUE4.so DT_NEEDED"
UE4="$WORK/apk/lib/arm64-v8a/libUE4.so"
if command -v patchelf >/dev/null; then
  patchelf --add-needed libdfmod.so "$UE4"
else
  # 无 patchelf：直接改 .dynamic，把最后一个 DT_NULL 前插一项 DT_NEEDED
  python3 - "$UE4" <<'PY'
import struct, sys
p = sys.argv[1]
d = open(p, 'rb').read()
# 找 .dynamic（PT_DYNAMIC）—— 简化：搜 DT_NULL(0) 连续 16 字节 0
# 完整实现用 lief；这里假设已装 lief
try:
    import lief
    b = lief.parse(p)
    b.add(lief.ELF.DynamicEntry(lief.ELF.DynamicEntry.TAG.NEEDED, "libdfmod.so"))
    b.write(p)
except ImportError:
    sys.exit("need lief: pip install lief")
PY
fi

echo "[4/6] repack"
apktool b -o "$WORK/out.apk" "$WORK/apk" >/dev/null

echo "[5/6] zipalign"
zipalign -f -p 4 "$WORK/out.apk" "$WORK/aligned.apk"

echo "[6/6] sign"
if [ -f debug.keystore ]; then KS=debug.keystore; else
  keytool -genkeypair -v -keystore debug.keystore -alias dfmod \
    -keyalg RSA -keysize 2048 -validity 10000 \
    -storepass dfmod -keypass dfmod -dname "CN=dfmod" >/dev/null
  KS=debug.keystore
fi
apksigner sign --ks "$KS" --ks-pass pass:dfmod --key-pass pass:dfmod \
  --out "$OUT" "$WORK/aligned.apk"

echo "done: $OUT"
echo "install: adb install -r $OUT"
