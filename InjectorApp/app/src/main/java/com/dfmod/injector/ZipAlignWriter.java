package com.dfmod.injector;

import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.CRC32;
import java.util.zip.Deflater;
import java.util.zip.ZipOutputStream;

/**
 * 可控对齐的 ZIP 写入器（等价 zipalign -p 4）。
 *
 * 为什么不用 java.util.zip.ZipOutputStream：它不支持指定对齐，
 * 也不写 0xD993 extra field。extractNativeLibs=false 的 APK
 * 要求所有 STORED 的 .so 数据起始偏移 4096 对齐，否则 PackageManager
 * 直接拒绝安装（INSTALL_FAILED_INVALID_APK）。
 *
 * 大文件（几百 MB 的 libUE4.so）走 File 流式接口，绝不进内存。
 */
public final class ZipAlignWriter implements Closeable {

    public static final int METHOD_STORE = 0;
    public static final int METHOD_DEFLATE = 8;
    public static final int ALIGN_SO = 4096;

    private static final class Central {
        byte[] name;
        byte[] extra;
        int method;
        int dosTime;
        int dosDate;
        long crc;
        long csize;
        long usize;
        long extAttr;
        long hdrOff;
    }

    private final OutputStream out;
    private final List<Central> cds = new ArrayList<>();
    private long offset;
    private final byte[] buf = new byte[1 << 16];

    public ZipAlignWriter(OutputStream out) {
        this.out = out;
    }

    // ==================================================================
    //  条目写入
    // ==================================================================

    /** STORED，数据来自文件（大 so 用这个，两遍流式：先算 CRC 再写） */
    public void addStored(String name, File src, int[] dateTime, long extAttr, int align)
            throws IOException {
        long crc = crc32(src);
        long size = src.length();
        long hdr = writeLocal(name, METHOD_STORE, dateTime, crc, size, size, extAttr, align);
        try (InputStream in = new FileInputStream(src)) {
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
                offset += n;
            }
        }
        addCentral(name, METHOD_STORE, dateTime, crc, size, size, extAttr, hdr, align);
    }

    /** STORED，数据在内存 */
    public void addStored(String name, byte[] data, int[] dateTime, long extAttr, int align)
            throws IOException {
        CRC32 c = new CRC32();
        c.update(data);
        long hdr = writeLocal(name, METHOD_STORE, dateTime, c.getValue(),
                data.length, data.length, extAttr, align);
        out.write(data);
        offset += data.length;
        addCentral(name, METHOD_STORE, dateTime, c.getValue(),
                data.length, data.length, extAttr, hdr, align);
    }

    /** DEFLATE，数据在内存（资源文件用这个） */
    public void addDeflated(String name, byte[] data, int[] dateTime, long extAttr, int level)
            throws IOException {
        CRC32 c = new CRC32();
        c.update(data);

        Deflater d = new Deflater(level < 0 ? 6 : level, true);
        d.setInput(data);
        d.finish();
        ByteArrayOutputStream bos = new ByteArrayOutputStream(Math.max(1024, data.length / 3));
        byte[] tmp = new byte[1 << 16];
        while (!d.finished()) {
            int n = d.deflate(tmp);
            bos.write(tmp, 0, n);
        }
        d.end();
        byte[] comp = bos.toByteArray();

        long hdr = writeLocal(name, METHOD_DEFLATE, dateTime, c.getValue(),
                comp.length, data.length, extAttr, 0);
        out.write(comp);
        offset += comp.length;
        addCentral(name, METHOD_DEFLATE, dateTime, c.getValue(),
                comp.length, data.length, extAttr, hdr, 0);
    }

    /** 原样搬运一个已压缩条目（不解压不重压，速度最快） */
    public void addRaw(String name, byte[] rawBody, int method, int[] dateTime,
                       long crc, long usize, long extAttr, int align) throws IOException {
        long hdr = writeLocal(name, method, dateTime, crc, rawBody.length, usize, extAttr, align);
        out.write(rawBody);
        offset += rawBody.length;
        addCentral(name, method, dateTime, crc, rawBody.length, usize, extAttr, hdr, align);
    }

    // ==================================================================
    //  内部
    // ==================================================================
    private long writeLocal(String name, int method, int[] dt, long crc,
                            long csize, long usize, long extAttr, int align) throws IOException {
        byte[] nb = name.getBytes(StandardCharsets.UTF_8);
        long hdrOff = offset;

        byte[] extra = alignExtra(hdrOff, nb.length, align);

        int[] td = dosDateTime(dt);
        ByteBuffer h = ByteBuffer.allocate(30).order(ByteOrder.LITTLE_ENDIAN);
        h.putInt(0x04034B50)
         .putShort((short) (align > 0 ? 20 : 20))
         .putShort((short) 0)
         .putShort((short) method)
         .putShort((short) td[0])
         .putShort((short) td[1])
         .putInt((int) crc)
         .putInt((int) csize)
         .putInt((int) usize)
         .putShort((short) nb.length)
         .putShort((short) extra.length);

        out.write(h.array());
        out.write(nb);
        out.write(extra);
        offset += 30 + nb.length + extra.length;
        return hdrOff;
    }

    private void addCentral(String name, int method, int[] dt, long crc, long csize,
                            long usize, long extAttr, long hdrOff, int align) {
        byte[] nb = name.getBytes(StandardCharsets.UTF_8);
        byte[] extra = alignExtra(hdrOff, nb.length, align);
        int[] td = dosDateTime(dt);

        Central c = new Central();
        c.name = nb;
        c.extra = extra;
        c.method = method;
        c.dosTime = td[0];
        c.dosDate = td[1];
        c.crc = crc;
        c.csize = csize;
        c.usize = usize;
        c.extAttr = extAttr;
        c.hdrOff = hdrOff;
        cds.add(c);
    }

    /** 计算让数据起始偏移 % align == 0 的 extra field */
    private static byte[] alignExtra(long hdrOff, int nameLen, int align) {
        if (align <= 0) return new byte[0];
        long base = hdrOff + 30 + nameLen;
        long pad = (align - (base + 4) % align) % align;
        int total = (int) (4 + pad);
        ByteBuffer b = ByteBuffer.allocate(total).order(ByteOrder.LITTLE_ENDIAN);
        b.putShort((short) 0xD993);
        b.putShort((short) pad);
        for (int i = 0; i < pad; i++) b.put((byte) 0);
        return b.array();
    }

    private static int[] dosDateTime(int[] dt) {
        int y = (dt == null || dt[0] < 1980) ? 2024 : dt[0];
        int mo = (dt == null) ? 1 : dt[1];
        int da = (dt == null) ? 1 : dt[2];
        int h = (dt == null) ? 0 : dt[3];
        int mi = (dt == null) ? 0 : dt[4];
        int s = (dt == null) ? 0 : dt[5];
        int time = (h << 11) | (mi << 5) | (s / 2);
        int date = ((y - 1980) << 9) | (mo << 5) | da;
        return new int[]{time, date};
    }

    private static long crc32(File f) throws IOException {
        CRC32 c = new CRC32();
        byte[] b = new byte[1 << 16];
        try (InputStream in = new FileInputStream(f)) {
            int n;
            while ((n = in.read(b)) > 0) c.update(b, 0, n);
        }
        return c.getValue();
    }

    public int entryCount() {
        return cds.size();
    }

    @Override
    public void close() throws IOException {
        long cdOff = offset;
        for (Central c : cds) {
            ByteBuffer h = ByteBuffer.allocate(46).order(ByteOrder.LITTLE_ENDIAN);
            h.putInt(0x02014B50)
             .putShort((short) 20)
             .putShort((short) 20)
             .putShort((short) 0)
             .putShort((short) c.method)
             .putShort((short) c.dosTime)
             .putShort((short) c.dosDate)
             .putInt((int) c.crc)
             .putInt((int) c.csize)
             .putInt((int) c.usize)
             .putShort((short) c.name.length)
             .putShort((short) c.extra.length)
             .putShort((short) 0)
             .putShort((short) 0)
             .putShort((short) 0)
             .putInt((int) c.extAttr)
             .putInt((int) c.hdrOff);
            out.write(h.array());
            out.write(c.name);
            out.write(c.extra);
            offset += 46 + c.name.length + c.extra.length;
        }
        long cdSize = offset - cdOff;

        ByteBuffer e = ByteBuffer.allocate(22).order(ByteOrder.LITTLE_ENDIAN);
        e.putInt(0x06054B50)
         .putShort((short) 0)
         .putShort((short) 0)
         .putShort((short) cds.size())
         .putShort((short) cds.size())
         .putInt((int) cdSize)
         .putInt((int) cdOff)
         .putShort((short) 0);
        out.write(e.array());
        offset += 22;
        out.flush();
        out.close();
    }

    /** 给外部用的常量别名 */
    public static int stored() { return ZipOutputStream.STORED; }
}