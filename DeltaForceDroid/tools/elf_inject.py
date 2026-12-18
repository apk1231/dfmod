#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
elf_inject.py — ELF64(aarch64) DT_NEEDED 注入器，零外部依赖。

为什么不用 patchelf / lief：
  libUE4.so 体积 300~800MB，patchelf 重排段表时经常 OOM 或直接把
  .dynamic 写坏；lief 对 Android 的 16KB page 对齐支持不完整。

原理（主路径）：
  1) 读 PT_DYNAMIC，把整个 Elf64_Dyn 数组复制到一个"洞穴(cave)"，
     复制时在原来的 DT_NULL 位置插入新的 DT_NEEDED，末尾补 DT_NULL。
  2) 字符串 "libdfmod.so" 写在 cave 里 dynamic 数组之后。
  3) 把 PT_DYNAMIC 的 p_offset / p_vaddr / p_filesz 改指到 cave。
  4) 新 DT_NEEDED 的 d_un.d_val = 字符串vaddr - DT_STRTAB vaddr
     （linker 做的是 strtab + d_val，所以偏移可以是任意正差值）。

洞穴来源（按优先级）：
  A. 最后一个 PT_LOAD 段末尾的文件 padding（段对齐产生，扩大
     p_filesz/p_memsz 即可把它纳入映射）。
  B. 兜底：原地改写一个"独占且足够长"的已有 DT_NEEDED 字符串。

作者注：改完的 so 必须 STORED + 4KB 对齐放进 APK，见 onekey.py。
"""

import argparse
import os
import struct
import sys

DT_NULL        = 0
DT_NEEDED      = 1
DT_STRTAB      = 5
PT_LOAD        = 1
PT_DYNAMIC     = 2
EM_AARCH64     = 183
EM_ARM         = 40

PHDR_FMT64 = "<IIQQQQQQ"          # type flags offset vaddr paddr filesz memsz align
PHDR_SZ64  = struct.calcsize(PHDR_FMT64)
DYN_FMT64  = "<QQ"
DYN_SZ64   = 16
EHDR64     = "<4sBBBBBxxxxxxxHHIQQQIHHHHHH"


class ElfError(Exception):
    pass


class Elf64:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.data = bytearray(f.read())
        self._parse()

    # ---------- 解析 ----------
    def _parse(self):
        d = self.data
        if len(d) < 64 or d[:4] != b"\x7fELF":
            raise ElfError("不是 ELF 文件")
        if d[4] != 2:
            raise ElfError("只支持 ELF64（三角洲行动安卓端是 64 位）")
        if d[5] != 1:
            raise ElfError("只支持小端")

        (ei, e_type, e_machine, e_version, e_entry, e_phoff, e_shoff,
         e_flags, e_ehsize, e_phentsize, e_phnum, e_shentsize,
         e_shnum, e_shstrndx) = struct.unpack_from(EHDR64, d, 0)
        del ei
        if e_machine not in (EM_AARCH64,):
            raise ElfError(f"e_machine={e_machine}，不是 aarch64")
        self.e_machine = e_machine
        self.e_phoff = e_phoff
        self.e_phentsize = e_phentsize
        self.e_phnum = e_phnum

        self.phdrs = []
        for i in range(e_phnum):
            off = e_phoff + i * e_phentsize
            (p_type, p_flags, p_offset, p_vaddr, p_paddr,
             p_filesz, p_memsz, p_align) = struct.unpack_from(PHDR_FMT64, d, off)
            self.phdrs.append({
                "idx": i, "off": off, "type": p_type, "flags": p_flags,
                "offset": p_offset, "vaddr": p_vaddr, "paddr": p_paddr,
                "filesz": p_filesz, "memsz": p_memsz, "align": p_align,
            })

        self.dynamic = next((p for p in self.phdrs if p["type"] == PT_DYNAMIC), None)
        if not self.dynamic:
            raise ElfError("没有 PT_DYNAMIC")

        self.dyns = []
        o = self.dynamic["offset"]
        while True:
            if o + DYN_SZ64 > len(d):
                raise ElfError("PT_DYNAMIC 越界")
            tag, val = struct.unpack_from(DYN_FMT64, d, o)
            self.dyns.append((tag, val, o))
            o += DYN_SZ64
            if tag == DT_NULL:
                break
            if len(self.dyns) > 4096:
                raise ElfError("dynamic 条目异常多")

        self.strtab_vaddr = next((v for t, v, _ in self.dyns if t == DT_STRTAB), None)
        if not self.strtab_vaddr:
            raise ElfError("没有 DT_STRTAB")

        self.needed = [(v, o) for t, v, o in self.dyns if t == DT_NEEDED]

    # ---------- 工具 ----------
    def vaddr_to_off(self, va):
        for p in self.phdrs:
            if p["type"] == PT_LOAD and p["vaddr"] <= va < p["vaddr"] + max(p["filesz"], p["memsz"]):
                return p["offset"] + (va - p["vaddr"])
        return None

    def read_cstr(self, off, cap=256):
        s = bytearray()
        while len(s) < cap and off + len(s) < len(self.data) and self.data[off + len(s)]:
            s.append(self.data[off + len(s)])
        return s.decode("latin1")

    def write(self):
        with open(self.path, "wb") as f:
            f.write(self.data)

    # ---------- 洞穴 ----------
    def find_cave(self, need, align=16):
        """策略 A：最后一个 PT_LOAD 段末尾的 padding"""
        loads = [p for p in self.phdrs if p["type"] == PT_LOAD]
        if not loads:
            return None
        last = max(loads, key=lambda p: p["vaddr"] + max(p["filesz"], p["memsz"]))

        seg_vend = last["vaddr"] + max(last["memsz"], last["filesz"])
        cave_va  = (seg_vend + align - 1) // align * align
        cave_off = last["offset"] + (cave_va - last["vaddr"])

        # 该区域是否被别的段占用
        for p in loads:
            if p is last:
                continue
            if p["offset"] < cave_off + need and cave_off < p["offset"] + p["filesz"]:
                return None

        file_need = cave_off + need
        if file_need > len(self.data):
            # 文件本身没有这么多字节 -> 追加（APK 里 so 是独立文件，允许增长）
            self.data.extend(b"\x00" * (file_need - len(self.data)))

        # 扩大最后一个段，把 cave 纳入映射
        new_filesz = cave_off + need - last["offset"]
        new_memsz  = max(last["memsz"], new_filesz)
        struct.pack_into(PHDR_FMT64, self.data, last["off"],
                         last["type"], last["flags"], last["offset"],
                         last["vaddr"], last["paddr"], new_filesz, new_memsz,
                         last["align"])
        last["filesz"] = new_filesz
        last["memsz"]  = new_memsz
        self._last_load = last
        return cave_off, cave_va

    # ---------- 注入 ----------
    def inject_needed(self, soname):
        name = soname.encode("latin1") + b"\x00"

        dyn_count = len(self.dyns)                       # 含原 DT_NULL
        new_count = dyn_count + 1                        # 新增一项，末尾仍留 DT_NULL
        dyn_size  = new_count * DYN_SZ64
        need      = dyn_size + len(name)

        cave = self.find_cave(need)
        if cave:
            return self._inject_relocate(cave, name, dyn_count, new_count, dyn_size)
        return self._inject_overwrite(name)

    def _inject_relocate(self, cave, name, dyn_count, new_count, dyn_size):
        cave_off, cave_va = cave
        d = self.data

        # 1. 复制 dynamic，把原 DT_NULL 换成 DT_NEEDED，末尾补 DT_NULL
        out = bytearray()
        for tag, val, _ in self.dyns:
            if tag == DT_NULL:
                out += struct.pack(DYN_FMT64, DT_NEEDED, 0)   # d_val 稍后填
            else:
                out += struct.pack(DYN_FMT64, tag, val)
        while len(out) < dyn_size - DYN_SZ64:
            out += b"\x00" * DYN_SZ64
        out += struct.pack(DYN_FMT64, DT_NULL, 0)
        assert len(out) == dyn_size, (len(out), dyn_size)

        # 2. 字符串紧跟 dynamic 数组
        str_off = cave_off + dyn_size
        str_va  = cave_va + dyn_size
        d[str_off:str_off + len(name)] = name

        # 3. 回填新 DT_NEEDED 的 d_val（相对 DT_STRTAB 的偏移）
        for i in range(new_count):
            o = cave_off + i * DYN_SZ64
            tag, val = struct.unpack_from(DYN_FMT64, d, o)
            if tag == DT_NEEDED and val == 0:
                struct.pack_into(DYN_FMT64, d, o, DT_NEEDED, str_va - self.strtab_vaddr)
                break

        # 4. PT_DYNAMIC 指向 cave
        dyn_ph = self.dynamic
        struct.pack_into(PHDR_FMT64, d, dyn_ph["off"],
                         PT_DYNAMIC, dyn_ph["flags"], cave_off, cave_va,
                         dyn_ph["paddr"], dyn_size, dyn_size, 8)

        # 5. 校验：新条目必须能被读回
        chk = struct.unpack_from(DYN_FMT64, d, cave_off + (new_count - 2) * DYN_SZ64)
        if chk[0] != DT_NEEDED:
            # 有些 dynamic 布局里 DT_NULL 不在倒数第一，扫描确认
            tags = [struct.unpack_from(DYN_FMT64, d, cave_off + i * DYN_SZ64)[0]
                    for i in range(new_count)]
            if DT_NEEDED not in tags:
                raise ElfError("注入后未找到新 DT_NEEDED")
        return ("relocate", cave_va, self.read_cstr(str_off))

    def _inject_overwrite(self, name):
        """策略 B：原地覆盖一个独占的 DT_NEEDED 字符串"""
        d = self.data
        strtab_off = self.vaddr_to_off(self.strtab_vaddr)
        if strtab_off is None:
            raise ElfError("DT_STRTAB 无法定位，且找不到洞穴")

        # 收集所有被引用的字符串区间（DT_NEEDED / DT_SONAME / DT_RPATH ...）
        refs = []
        for tag, val, _ in self.dyns:
            if tag == DT_NULL:
                continue
            if tag in (DT_NEEDED,) or 14 <= tag <= 15 or tag == 30:
                s = strtab_off + val
                e = s
                while e < len(d) and d[e]:
                    e += 1
                refs.append((s, e))

        body = name[:-1]
        for tag, val, dyn_off in self.dyns:
            if tag != DT_NEEDED:
                continue
            s = strtab_off + val
            e = s
            while e < len(d) and d[e]:
                e += 1
            room = e - s + 1                       # 含结尾 NUL
            if room < len(name):
                continue
            # 必须独占：没有其他引用落进 [s, e]
            occupied = any(rs < e and s < re for (rs, re) in refs if (rs, re) != (s, e))
            if occupied:
                continue
            old = self.read_cstr(s)
            d[s:s + len(name)] = name
            struct.pack_into(DYN_FMT64, d, dyn_off, DT_NEEDED, val)
            return ("overwrite", s - strtab_off, f"{old} -> {body.decode()}")

        raise ElfError("既没有可用洞穴，也没有可覆盖的独占 DT_NEEDED 字符串")


def main():
    ap = argparse.ArgumentParser(description="ELF64 aarch64 DT_NEEDED 注入器")
    ap.add_argument("target", help="要改的 so，例如 libUE4.so")
    ap.add_argument("--lib", default="libdfmod.so", help="要注入的依赖名（默认 libdfmod.so）")
    ap.add_argument("-o", "--output", help="输出路径，默认原地覆盖")
    ap.add_argument("--dry-run", action="store_true", help="只打印计划，不落盘")
    args = ap.parse_args()

    if args.output and args.output != args.target:
        with open(args.target, "rb") as fi, open(args.output, "wb") as fo:
            fo.write(fi.read())
        args.target = args.output

    elf = Elf64(args.target)
    print(f"[*] {os.path.basename(args.target)}  phnum={elf.e_phnum}  "
          f"dyn={len(elf.dyns)}项  needed={len(elf.needed)}项")

    mode, where, detail = elf.inject_needed(args.lib)
    print(f"[+] 注入方式 = {mode}")
    print(f"[+] 位置     = 0x{where:x}")
    print(f"[+] 详情     = {detail}")

    if args.dry_run:
        print("[!] dry-run，未写盘")
        return 0
    elf.write()
    print(f"[+] 已写入 {args.target}  ({os.path.getsize(args.target)} 字节)")

    # 回读验证
    chk = Elf64(args.target)
    names = []
    st = chk.vaddr_to_off(chk.strtab_vaddr)
    for val, _ in chk.needed:
        names.append(chk.read_cstr(st + val, 64))
    if args.lib not in names:
        print("[!] 警告：回读 DT_NEEDED 列表里没找到目标名")
        return 1
    print(f"[✓] 回读确认 DT_NEEDED 含 {args.lib}（共 {len(names)} 项依赖）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
