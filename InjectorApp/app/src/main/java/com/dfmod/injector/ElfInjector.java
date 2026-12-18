package com.dfmod.injector;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * ELF64(aarch64) DT_NEEDED 注入器，逻辑与 tools/elf_inject.py 一致。
 *
 * 全程流式：libUE4.so 可能几百 MB，绝不能整个读进内存。
 * 解析只读 ELF header + program header 表 + .dynamic 数组（几 KB），
 * 修改点用 TreeMap&lt;offset, bytes&gt; 记录，最后流式拷贝一遍原文件、
 * 在指定偏移覆盖写入。
 *
 * 注入方式：
 *   relocate  —— 把 Elf64_Dyn 数组搬到最后一个 PT_LOAD 段末尾的文件
 *                padding 里（扩大 p_filesz/p_memsz 把它纳入映射），
 *                原 DT_NULL 位置换成新 DT_NEEDED，末尾补 DT_NULL，
 *                PT_DYNAMIC 改指新数组；字符串写在数组后面，
 *                d_val = 字符串vaddr - DT_STRTAB vaddr。
 *   overwrite —— padding 不够时，原地覆盖一个"独占且足够长"的
 *                DT_NEEDED 字符串（不改变文件长度）。
 */
public final class ElfInjector {

    private static final int PT_LOAD = 1;
    private static final int PT_DYNAMIC = 2;
    private static final int DT_NULL = 0;
    private static final int DT_NEEDED = 1;
    private static final int DT_STRTAB = 5;
    private static final int EM_AARCH64 = 183;

    public static final class Result {
        public String mode;
        public long where;
        public String detail;
        public String toString() {
            return mode + " @0x" + Long.toHexString(where) + " (" + detail + ")";
        }
    }

    private static final class Phdr {
        long fileOff;      // 该 phdr 条目在文件里的偏移
        int type;
        long flags;
        long offset, vaddr, paddr, filesz, memsz, align;
    }

    private static final class Elf {
        int e_phnum;
        long fileLen;
        Phdr[] phdrs;
        Phdr dynamic;
        long[] dynTag;
        long[] dynVal;
        long[] dynOff;      // 每个 dynamic 条目的文件偏移
        int dynCount;
        long strtabVaddr;
        long strtabOff;     // -1 表示没读到
        byte[] strtab;
    }

    // ==================================================================
    //  公开入口
    // ==================================================================
    public static Result inject(File src, File dst, String depName) throws IOException {
        Elf e = parse(src);
        TreeMap<Long, byte[]> patches = new TreeMap<>();
        Result r = plan(e, depName, patches);
        apply(src, dst, patches);
        return r;
    }

    // ==================================================================
    //  解析
    // ==================================================================
    private static Elf parse(File f) throws IOException {
        try (RandomAccessFile raf = new RandomAccessFile(f, "r")) {
            Elf e = new Elf();
            e.fileLen = raf.length();
            if (e.fileLen < 64) throw new IOException("文件太小，不是 ELF");

            byte[] eh = new byte[64];
            raf.readFully(eh);
            ByteBuffer b = ByteBuffer.wrap(eh).order(ByteOrder.LITTLE_ENDIAN);
            if (b.getInt(0) != 0x464C457F) throw new IOException("不是 ELF 文件");
            if (eh[4] != 2) throw new IOException("不是 ELF64");
            if (eh[5] != 1) throw new IOException("不是小端");
            int machine = b.getShort(18) & 0xFFFF;
            if (machine != EM_AARCH64)
                throw new IOException("e_machine=" + machine + "，不是 aarch64");

            long e_phoff = b.getLong(32);
            int e_phentsize = b.getShort(54) & 0xFFFF;
            int e_phnum = b.getShort(56) & 0xFFFF;
            if (e_phnum <= 0 || e_phnum > 512) throw new IOException("phnum 异常: " + e_phnum);
            e.e_phnum = e_phnum;

            byte[] phbuf = new byte[e_phentsize * e_phnum];
            raf.seek(e_phoff);
            raf.readFully(phbuf);
            ByteBuffer pb = ByteBuffer.wrap(phbuf).order(ByteOrder.LITTLE_ENDIAN);

            e.phdrs = new Phdr[e_phnum];
            for (int i = 0; i < e_phnum; i++) {
                int o = i * e_phentsize;
                Phdr p = new Phdr();
                p.type = pb.getInt(o);
                p.flags = pb.getInt(o + 4) & 0xFFFFFFFFL;
                p.offset = pb.getLong(o + 8);
                p.vaddr = pb.getLong(o + 16);
                p.paddr = pb.getLong(o + 24);
                p.filesz = pb.getLong(o + 32);
                p.memsz = pb.getLong(o + 40);
                p.align = pb.getLong(o + 48);
                p.fileOff = e_phoff + o;
                e.phdrs[i] = p;
                if (p.type == PT_DYNAMIC) e.dynamic = p;
            }
            if (e.dynamic == null) throw new IOException("没有 PT_DYNAMIC");

            // 读 .dynamic 数组（到 DT_NULL 为止）
            List<Long> tags = new ArrayList<>(), vals = new ArrayList<>(), offs = new ArrayList<>();
            long off = e.dynamic.offset;
            byte[] d16 = new byte[16];
            while (true) {
                if (off + 16 > e.fileLen) break;
                raf.seek(off);
                raf.readFully(d16);
                ByteBuffer db = ByteBuffer.wrap(d16).order(ByteOrder.LITTLE_ENDIAN);
                long tag = db.getLong(0), val = db.getLong(8);
                tags.add(tag);
                vals.add(val);
                offs.add(off);
                if (tag == DT_NULL) break;
                if (tags.size() > 4096) throw new IOException("dynamic 条目异常");
                off += 16;
            }
            e.dynCount = tags.size();
            e.dynTag = new long[e.dynCount];
            e.dynVal = new long[e.dynCount];
            e.dynOff = new long[e.dynCount];
            for (int i = 0; i < e.dynCount; i++) {
                e.dynTag[i] = tags.get(i);
                e.dynVal[i] = vals.get(i);
                e.dynOff[i] = offs.get(i);
            }

            // DT_STRTAB
            e.strtabVaddr = Long.MIN_VALUE;
            for (int i = 0; i < e.dynCount; i++)
                if (e.dynTag[i] == DT_STRTAB) e.strtabVaddr = e.dynVal[i];
            if (e.strtabVaddr == Long.MIN_VALUE) throw new IOException("没有 DT_STRTAB");

            // 读 .dynstr（通常 < 1MB，全读进内存方便策略 B 判断）
            e.strtabOff = vaddrToOff(e, e.strtabVaddr);
            if (e.strtabOff >= 0) {
                long max = Math.min(4L << 20, e.fileLen - e.strtabOff);
                if (max > 0) {
                    e.strtab = new byte[(int) max];
                    raf.seek(e.strtabOff);
                    raf.readFully(e.strtab);
                }
            }
            return e;
        }
    }

    private static long vaddrToOff(Elf e, long va) {
        for (Phdr p : e.phdrs) {
            if (p.type != PT_LOAD) continue;
            long end = p.vaddr + Math.max(p.filesz, p.memsz);
            if (va >= p.vaddr && va < end) return p.offset + (va - p.vaddr);
        }
        return -1;
    }

    // ==================================================================
    //  规划
    // ==================================================================
    private static Result plan(Elf e, String depName, TreeMap<Long, byte[]> patches)
            throws IOException {
        byte[] name = (depName + "\u0000").getBytes(StandardCharsets.ISO_8859_1);
        int newCount = e.dynCount + 1;
        int dynSize = newCount * 16;
        int need = dynSize + name.length;

        // ---- 策略 A：最后一个 PT_LOAD 段末尾 padding ----
        Phdr last = null;
        for (Phdr p : e.phdrs) {
            if (p.type != PT_LOAD) continue;
            if (last == null) { last = p; continue; }
            long a = p.vaddr + Math.max(p.memsz, p.filesz);
            long b = last.vaddr + Math.max(last.memsz, last.filesz);
            if (a > b) last = p;
        }
        if (last != null) {
            long segVend = last.vaddr + Math.max(last.memsz, last.filesz);
            long caveVa = (segVend + 15) & ~15L;
            long caveOff = last.offset + (caveVa - last.vaddr);

            boolean conflict = false;
            for (Phdr p : e.phdrs) {
                if (p == last || p.type != PT_LOAD) continue;
                if (p.offset < caveOff + need && caveOff < p.offset + p.filesz) {
                    conflict = true;
                    break;
                }
            }
            if (!conflict && caveOff + need <= e.fileLen) {
                // 扩大最后一个段，把 cave 纳入映射
                long newFilesz = caveOff + need - last.offset;
                long newMemsz = Math.max(last.memsz, newFilesz);
                patches.put(last.fileOff,
                        phdrBytes(last.type, last.flags, last.offset, last.vaddr,
                                last.paddr, newFilesz, newMemsz, last.align));
                // PT_DYNAMIC 指向 cave
                Phdr d = e.dynamic;
                patches.put(d.fileOff,
                        phdrBytes(PT_DYNAMIC, d.flags, caveOff, caveVa,
                                d.paddr, dynSize, dynSize, 8));
                // 新 dynamic 数组 + 字符串
                patches.put(caveOff, buildDyn(e, dynSize, name, caveVa));

                Result r = new Result();
                r.mode = "relocate";
                r.where = caveVa;
                r.detail = "cave 0x" + Long.toHexString(caveVa)
                        + " / dyn " + newCount + " 项";
                return r;
            }
        }

        // ---- 策略 B：覆盖独占 DT_NEEDED 字符串 ----
        if (e.strtab == null || e.strtabOff < 0)
            throw new IOException("既没有可用 padding，也读不到 .dynstr");

        // 所有字符串引用区间
        List<long[]> refs = new ArrayList<>();
        for (int i = 0; i < e.dynCount; i++) {
            long tag = e.dynTag[i];
            boolean isStr = (tag == DT_NEEDED) || tag == 14 || tag == 15 || tag == 29 || tag == 30;
            if (!isStr) continue;
            long s = e.dynVal[i];
            long end = s;
            while (end < e.strtab.length && e.strtab[(int) end] != 0) end++;
            refs.add(new long[]{s, end});
        }

        for (int i = 0; i < e.dynCount; i++) {
            if (e.dynTag[i] != DT_NEEDED) continue;
            long s = e.dynVal[i];
            long end = s;
            while (end < e.strtab.length && e.strtab[(int) end] != 0) end++;
            long room = end - s + 1;
            if (room < name.length) continue;

            boolean occupied = false;
            for (long[] r : refs) {
                if (r[0] == s && r[1] == end) continue;
                if (r[0] < end + 1 && s < r[1]) { occupied = true; break; }
            }
            if (occupied) continue;

            String old = new String(e.strtab, (int) s, (int) (end - s), StandardCharsets.ISO_8859_1);
            byte[] patch = new byte[(int) (end - s + 1)];
            System.arraycopy(name, 0, patch, 0, name.length);
            // 剩余位置保持 0（截断旧字符串）
            long fileOff = e.strtabOff + s;
            patches.put(fileOff, patch);

            Result r = new Result();
            r.mode = "overwrite";
            r.where = s;
            r.detail = old + " -> " + depName;
            return r;
        }

        throw new IOException("找不到可注入点：padding 不足且没有可覆盖的独占 DT_NEEDED");
    }

    private static byte[] buildDyn(Elf e, int dynSize, byte[] name, long caveVa)
            throws IOException {
        ByteBuffer buf = ByteBuffer.allocate(dynSize + name.length)
                .order(ByteOrder.LITTLE_ENDIAN);
        for (int i = 0; i < e.dynCount; i++) {
            long tag = e.dynTag[i];
            if (tag == DT_NULL) {
                buf.putLong(DT_NEEDED);
                buf.putLong(0);          // d_val 回填
            } else {
                buf.putLong(tag);
                buf.putLong(e.dynVal[i]);
            }
        }
        buf.putLong(DT_NULL);
        buf.putLong(0);

        int strPos = dynSize;
        long strVa = caveVa + strPos;
        buf.position(strPos);
        buf.put(name);

        for (int i = 0; i < dynSize / 16; i++) {
            int o = i * 16;
            if (buf.getLong(o) == DT_NEEDED && buf.getLong(o + 8) == 0) {
                buf.putLong(o + 8, strVa - e.strtabVaddr);
                break;
            }
        }
        return buf.array();
    }

    private static byte[] phdrBytes(int type, long flags, long offset, long vaddr,
                                    long paddr, long filesz, long memsz, long align) {
        return ByteBuffer.allocate(56).order(ByteOrder.LITTLE_ENDIAN)
                .putInt(type)
                .putInt((int) flags)
                .putLong(offset)
                .putLong(vaddr)
                .putLong(paddr)
                .putLong(filesz)
                .putLong(memsz)
                .putLong(align)
                .array();
    }

    // ==================================================================
    //  流式应用（长度不变，全部是原地覆盖）
    // ==================================================================
    private static void apply(File src, File dst, TreeMap<Long, byte[]> patches)
            throws IOException {
        try (RandomAccessFile r = new RandomAccessFile(src, "r");
             OutputStream out = new BufferedOutputStream(new FileOutputStream(dst), 1 << 20)) {

            byte[] buf = new byte[1 << 16];
            long pos = 0;
            long len = r.length();

            for (Map.Entry<Long, byte[]> en : patches.entrySet()) {
                long off = en.getKey();
                byte[] val = en.getValue();
                if (off < 0 || off + val.length > len)
                    throw new IOException("patch 越界 @0x" + Long.toHexString(off));

                while (pos < off) {
                    int n = r.read(buf, 0, (int) Math.min(buf.length, off - pos));
                    if (n <= 0) throw new IOException("读到 EOF");
                    out.write(buf, 0, n);
                    pos += n;
                }
                out.write(val);
                r.seek(off + val.length);
                pos = off + val.length;
            }

            r.seek(pos);
            int n;
            while ((n = r.read(buf)) > 0) out.write(buf, 0, n);
        }
    }

    /** 只读 DT_NEEDED 列表，用于注入后回读校验 */
    public static List<String> readNeeded(File so) throws IOException {
        Elf e = parse(so);
        List<String> out = new ArrayList<>();
        if (e.strtab == null) return out;
        for (int i = 0; i < e.dynCount; i++) {
            if (e.dynTag[i] != DT_NEEDED) continue;
            int s = (int) e.dynVal[i];
            int end = s;
            while (end < e.strtab.length && e.strtab[end] != 0) end++;
            out.add(new String(e.strtab, s, end - s, StandardCharsets.ISO_8859_1));
        }
        return out;
    }
}