#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
onekey.py — 三角洲行动安卓端 一键注入

    python tools/onekey.py 三角洲.apk
    ->  out/三角洲-dfmod.apk   （已注入 + 已对齐 + 已签名）

做五件事：
  1. 从 APK 里取出主 so（自动识别 libUE4.so），用 elf_inject.py 加 DT_NEEDED
  2. 把编译好的 libdfmod.so 塞进 lib/arm64-v8a/
  3. 重打包：so 全部 STORED + 4096 对齐（extractNativeLibs=false 必须）
  4. 清掉旧签名，apksigner 重签（没有 apksigner 时退化成 jarsigner v1 并告警）
  5. --install 直接 adb install -r

外部依赖只有 Android build-tools 的 apksigner（签名绕不开，v2/v3 需要）。
zip 对齐是自己实现的，不需要 zipalign。
"""

import argparse
import os
import shutil
import struct
import subprocess
import sys
import time
import zipfile
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import elf_inject  # noqa: E402

ALIGN = 4096
import re
SIG_SKIP = re.compile(r"^META-INF/.*\.(SF|RSA|DSA|EC)$|^META-INF/MANIFEST\.MF$"
                      r"|^META-INF/androidx\..*\.version$|^META-INF/com/android/build/gradle/app-metadata\.properties$",
                      re.I)


# ======================================================================
#  最小 ZIP 写入器（可控对齐）
# ======================================================================
class ZipOut:
    def __init__(self, path):
        self.f = open(path, "wb")
        self.cds = []
        self.n = 0

    def add(self, name, data, method=zipfile.ZIP_STORED, date_time=None,
            ext_attr=0, compress_level=6, align=0):
        if date_time is None:
            date_time = time.localtime()[:6]
        nb = name.encode("utf-8")
        crc = zlib.crc32(data) & 0xFFFFFFFF

        if method == zipfile.ZIP_DEFLATED:
            co = zlib.compressobj(compress_level, zlib.DEFLATED, -15)
            body = co.compress(data) + co.flush()
        else:
            body = data

        hdr_off = self.f.tell()

        extra = b""
        if align:
            base = hdr_off + 30 + len(nb)
            pad = (align - (base + 4) % align) % align
            extra = struct.pack("<HH", 0xD993, pad) + b"\x00" * pad

        dos_time = (date_time[3] << 11) | (date_time[4] << 5) | (date_time[5] // 2)
        dos_date = ((date_time[0] - 1980) << 9) | (date_time[1] << 5) | date_time[2]

        self.f.write(struct.pack(
            "<IHHHHHIIIHH",
            0x04034B50, 20, 0, method, dos_time, dos_date,
            crc, len(body), len(data), len(nb), len(extra)))
        self.f.write(nb)
        self.f.write(extra)
        self.f.write(body)

        self.cds.append((nb, extra, method, dos_time, dos_date, crc,
                         len(body), len(data), ext_attr, hdr_off))
        self.n += 1
        return hdr_off

    def close(self):
        cd_off = self.f.tell()
        for (nb, extra, method, t, dt, crc, csz, usz, xa, off) in self.cds:
            self.f.write(struct.pack(
                "<IHHHHHHIIIHHHHHII",
                0x02014B50, 20, 20, 0, method, t, dt, crc, csz, usz,
                len(nb), len(extra), 0, 0, 0, xa, off))
            self.f.write(nb)
            self.f.write(extra)
        cd_sz = self.f.tell() - cd_off
        self.f.write(struct.pack("<IHHHHIIH",
                                 0x06054B50, 0, 0, self.n, self.n, cd_sz, cd_off, 0))
        self.f.close()


# ======================================================================
#  工具定位
# ======================================================================
def find_tool(name):
    p = shutil.which(name) or shutil.which(name + ".bat")
    if p:
        return p
    roots = [os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"),
             os.path.expanduser("~/AppData/Local/Android/Sdk"),
             os.path.expanduser("~/Library/Android/sdk"),
             "/opt/android-sdk"]
    cands = []
    for r in roots:
        if not r or not os.path.isdir(r):
            continue
        bt = os.path.join(r, "build-tools")
        if not os.path.isdir(bt):
            continue
        for v in sorted(os.listdir(bt), reverse=True):
            for ext in ("", ".bat", ".exe"):
                c = os.path.join(bt, v, name + ext)
                if os.path.isfile(c):
                    cands.append(c)
    return cands[0] if cands else None


def run(cmd, **kw):
    print("  $ " + " ".join(str(c) for c in cmd))
    return subprocess.run([str(c) for c in cmd], **kw)


# ======================================================================
#  主流程
# ======================================================================
def detect_main_so(zf):
    """找主 so：优先 libUE4.so，其次 lib/arm64 下最大的 so"""
    names = [n for n in zf.namelist() if n.startswith("lib/arm64") and n.endswith(".so")]
    if not names:
        names = [n for n in zf.namelist() if n.endswith(".so")]
    if not names:
        raise SystemExit("[x] APK 里找不到任何 .so")
    for pref in ("libUE4.so", "libunity.so", "libil2cpp.so", "libmain.so"):
        for n in names:
            if n.endswith("/" + pref):
                return n
    biggest = max(names, key=lambda n: zf.getinfo(n).file_size)
    print(f"[?] 没找到常见主模块，按体积选：{biggest}")
    return biggest


def ensure_keystore(path, alias="dfmod", pw="dfmod"):
    if os.path.isfile(path):
        return path
    keytool = find_tool("keytool")
    if not keytool:
        raise SystemExit("[x] 找不到 keytool（JDK），无法生成签名库")
    print(f"[*] 生成签名库 {path}")
    run([keytool, "-genkeypair", "-v", "-keystore", path, "-alias", alias,
         "-keyalg", "RSA", "-keysize", 2048, "-validity", "10000",
         "-storepass", pw, "-keypass", pw,
         "-dname", f"CN={alias}, OU=dev, O=dev, L=x, S=x, C=CN"],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return path


def sign_apk(apk, ks, alias="dfmod", pw="dfmod"):
    apksigner = find_tool("apksigner")
    if apksigner:
        r = run([apksigner, "sign", "--ks", ks, "--ks-key-alias", alias,
                 "--ks-pass", f"pass:{pw}", "--key-pass", f"pass:{pw}",
                 "--v1-signing-enabled", "true",
                 "--v2-signing-enabled", "true",
                 "--v3-signing-enabled", "true", apk])
        if r.returncode != 0:
            raise SystemExit("[x] apksigner 签名失败")
        return "apksigner(v1+v2+v3)"

    jarsigner = find_tool("jarsigner")
    if jarsigner:
        print("[!] 没装 apksigner，退化成 jarsigner（只有 v1 方案）。")
        print("    targetSdk>=30 的设备会拒绝安装 v1-only 包，请装 build-tools。")
        run([jarsigner, "-keystore", ks, "-storepass", pw, "-keypass", pw,
             apk, alias], stdout=subprocess.DEVNULL)
        return "jarsigner(v1 only)"
    return None


def main():
    ap = argparse.ArgumentParser(
        description="三角洲行动安卓端 一键注入",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="""示例:
  python tools/onekey.py df.apk
  python tools/onekey.py df.apk --so build/libdfmod.so --install
  python tools/onekey.py df.apk --lib libUE4.so --out patched.apk --no-sign
""")
    ap.add_argument("apk", help="原始 APK")
    ap.add_argument("--so", help="libdfmod.so 路径（默认找 gradle 产物）")
    ap.add_argument("--out", help="输出 APK（默认 out/<原名>-dfmod.apk）")
    ap.add_argument("--lib", default="libUE4.so", help="注入目标 so 名")
    ap.add_argument("--dep", default="libdfmod.so", help="注入的依赖名")
    ap.add_argument("--abi", default="arm64-v8a")
    ap.add_argument("--ks", default="debug.keystore")
    ap.add_argument("--install", action="store_true", help="完成后 adb install -r")
    ap.add_argument("--no-sign", action="store_true")
    ap.add_argument("--keep-order", action="store_true", default=True)
    args = ap.parse_args()

    if not os.path.isfile(args.apk):
        raise SystemExit(f"[x] 找不到 APK: {args.apk}")

    # ---- 定位模块 so ----
    so_path = args.so
    if not so_path:
        guess = [
            "app/build/intermediates/cmake/release/obj/arm64-v8a/libdfmod.so",
            "build/intermediates/cmake/release/obj/arm64-v8a/libdfmod.so",
            "build/outputs/aar/libdfmod.so",
            "out/libdfmod.so",
        ]
        so_path = next((g for g in guess if os.path.isfile(g)), None)
        if not so_path:
            hits = []
            for root, _, files in os.walk("."):
                if "libdfmod.so" in files:
                    hits.append(os.path.join(root, "libdfmod.so"))
            so_path = hits[0] if hits else None
    if not so_path or not os.path.isfile(so_path):
        raise SystemExit("[x] 找不到 libdfmod.so。先编译：\n"
                         "      ./gradlew assembleRelease   或   bash tools/build.sh")

    out = args.out or os.path.join(
        "out", os.path.splitext(os.path.basename(args.apk))[0] + "-dfmod.apk")
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    tmp = out + ".tmp"

    print(f"[*] 输入   {args.apk}")
    print(f"[*] 模块   {so_path} ({os.path.getsize(so_path)} 字节)")
    print(f"[*] 输出   {out}")

    zf = zipfile.ZipFile(args.apk, "r")

    # ---- 找注入目标 ----
    target_name = None
    for n in zf.namelist():
        if n.endswith("/" + args.lib) and f"lib/{args.abi}" in n:
            target_name = n
            break
    if not target_name:
        target_name = detect_main_so(zf)
        args.lib = os.path.basename(target_name)
    info = zf.getinfo(target_name)
    print(f"[*] 主模块 {target_name}  method={'STORED' if info.compress_type==0 else 'DEFLATED'}"
          f"  size={info.file_size}")

    # ---- ELF 注入 ----
    work = os.path.join("out", "_work")
    os.makedirs(work, exist_ok=True)
    tgt_local = os.path.join(work, args.lib)
    with open(tgt_local, "wb") as f:
        f.write(zf.read(target_name))
    print(f"[*] DT_NEEDED 注入 {args.lib} -> +{args.dep}")
    e = elf_inject.Elf64(tgt_local)
    mode, where, detail = e.inject_needed(args.dep)
    e.write()
    print(f"    方式={mode}  位置=0x{where:x}  {detail}")
    with open(tgt_local, "rb") as f:
        tgt_new = f.read()

    with open(so_path, "rb") as f:
        mod_bytes = f.read()
    dep_name = f"lib/{args.abi}/{args.dep}"

    # ---- 重打包 ----
    print("[*] 重打包（so 全部 STORED + 4096 对齐，剔除旧签名）")
    zo = ZipOut(tmp)
    skipped, copied, injected = 0, 0, 0
    for n in zf.namelist():
        i = zf.getinfo(n)
        if i.is_dir():
            continue
        if SIG_SKIP.match(n):
            skipped += 1
            continue
        data = zf.read(n)
        is_so = n.endswith(".so") and n.startswith(f"lib/{args.abi}")
        method = (zipfile.ZIP_STORED if is_so else i.compress_type)
        align = ALIGN if (is_so and method == zipfile.ZIP_STORED) else 0
        if n == target_name:
            data, method, align = tgt_new, zipfile.ZIP_STORED, ALIGN
            injected += 1
        zo.add(n, data, method=method, date_time=i.date_time,
               ext_attr=i.external_attr, align=align)
        copied += 1

        # 主 so 之后紧跟我们的模块，保证 linker 解析依赖时能找到
        if n == target_name:
            zo.add(dep_name, mod_bytes, method=zipfile.ZIP_STORED,
                   date_time=i.date_time, ext_attr=(0o644 << 16), align=ALIGN)
            injected += 1
    if not any(c[0].decode().endswith(args.dep) for c in zo.cds):
        zo.add(dep_name, mod_bytes, method=zipfile.ZIP_STORED,
               ext_attr=(0o644 << 16), align=ALIGN)
        injected += 1
    zo.close()
    zf.close()
    print(f"    复制 {copied} 项 / 注入 {injected} 项 / 剔除旧签名 {skipped} 项")

    # ---- 对齐自检 ----
    with zipfile.ZipFile(tmp) as chk:
        bad = []
        for n in chk.namelist():
            if not n.startswith(f"lib/{args.abi}") or not n.endswith(".so"):
                continue
            i = chk.getinfo(n)
            if i.compress_type != zipfile.ZIP_STORED:
                bad.append(f"{n} 不是 STORED")
                continue
            off = i.header_offset + 30 + len(n.encode()) + len(i.extra)
            if off % ALIGN:
                bad.append(f"{n} 未对齐 (off={off})")
        if bad:
            for b in bad:
                print("[!] " + b)
        else:
            print("[✓] 所有 arm64 so 均 STORED + 4096 对齐")

    # ---- 签名 ----
    if args.no_sign:
        shutil.move(tmp, out)
        print("[!] 跳过签名（--no-sign），装不上属正常")
        return 0

    ks = ensure_keystore(args.ks)
    how = sign_apk(tmp, ks)
    if how is None:
        shutil.move(tmp, out)
        print("[x] 没找到 apksigner/jarsigner，已输出未签名包 " + out)
        print("    手动签名: apksigner sign --ks debug.keystore --ks-pass pass:dfmod " + out)
        return 1
    shutil.move(tmp, out)
    print(f"[✓] 已签名（{how}）-> {out}")

    # ---- 验证 ----
    with zipfile.ZipFile(out) as vz:
        if dep_name not in vz.namelist():
            print("[x] 验证失败：APK 里没有 " + dep_name)
            return 1
        raw = vz.read(target_name)
    vpath = os.path.join(work, "verify.so")
    with open(vpath, "wb") as f:
        f.write(raw)
    ve = elf_inject.Elf64(vpath)
    st = ve.vaddr_to_off(ve.strtab_vaddr)
    names = [ve.read_cstr(st + v, 64) for v, _ in ve.needed]
    print(f"[✓] 回读 DT_NEEDED: {names[-6:]}")
    if args.dep not in names:
        print("[x] DT_NEEDED 里没看到 " + args.dep)
        return 1

    # ---- 安装 ----
    if args.install:
        adb = find_tool("adb")
        if not adb:
            print("[!] 找不到 adb，跳过安装")
            return 0
        print("[*] adb install -r （会覆盖原签名包，先卸载或保留 -r 视设备情况）")
        r = run([adb, "install", "-r", "-d", out])
        if r.returncode != 0:
            print("[!] 直接安装失败，多半是签名不一致，先卸载：")
            print(f"    adb uninstall <包名> && adb install -r {out}")
            print("    （卸载会清掉游戏本地数据，账号进度在服务端，不影响）")
        else:
            print("[✓] 已安装")
    return 0


if __name__ == "__main__":
    sys.exit(main())
