package com.dfmod.injector;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.security.KeyPair;
import java.security.MessageDigest;
import java.security.Signature;
import java.security.cert.X509Certificate;

/**
 * APK Signature Scheme v2 签名器（纯 JDK，无 BouncyCastle）。
 *
 * 结构（AOSP apksig 规范）：
 *
 *   APK = [ZIP 条目] [APK Signing Block] [中央目录] [EOCD]
 *
 *   Signing Block:
 *     uint64  blockSize              // 本字段之后的字节数
 *     pair*   uint64 pairLen(含ID) + uint32 ID + value
 *     uint64  blockSize              // 重复一次
 *     char[16] "APK Sig Block 42"
 *
 *   v2 block (ID 0x7109871a) 的 value：
 *     length-prefixed sequence of length-prefixed signers:
 *       signer:
 *         length-prefixed signed data:
 *           seq of LP digest: uint32 algId + LP(digestBytes)
 *           seq of LP certificate
 *           seq of LP additional attribute
 *         seq of LP signature: uint32 algId + LP(sigBytes)
 *         LP subjectPublicKeyInfo
 *
 *   内容摘要（覆盖三段，挖掉签名块本身）：
 *     每段按 1MB 切块，chunk = SHA256( 0xa5 || uint32le(len) || data )
 *     top   = SHA256( 0x5a || uint32le(chunkCount) || concat(chunk 摘要) )
 *     EOCD 段用原始 cdOffset 值参与摘要（验签方也用同一值）
 */
public final class ApkSignerV2 {

    public static final int BLOCK_ID_V2 = 0x7109871A;
    private static final byte[] MAGIC = "APK Sig Block 42".getBytes();
    private static final int CHUNK_MAX = 1024 * 1024;
    private static final int ALG_RSA_PKCS1_SHA256 = 0x0103;

    private ApkSignerV2() {}

    /** 原地签名：生成签名块并插入中央目录之前 */
    public static void sign(File apk, KeyPair kp, X509Certificate cert) throws Exception {
        Eocd eocd = readEocd(apk);
        long cdOff = eocd.cdOffset;

        byte[] signedData = buildSignedData(apk, eocd, cert.getEncoded());
        byte[] block = buildBlock(signedData, kp, cert);

        File tmp = new File(apk.getParentFile(), apk.getName() + ".v2tmp");
        try (RandomAccessFile r = new RandomAccessFile(apk, "r");
             RandomAccessFile w = new RandomAccessFile(tmp, "rw")) {
            w.setLength(0);
            copy(r, w, 0, cdOff);                            // ZIP 条目区
            w.write(block);                                  // 签名块
            copy(r, w, cdOff, apk.length() - cdOff);         // 中央目录 + EOCD

            // 回填 EOCD 的 cdOffset = 原 cdOff + block.length
            long newCdOff = cdOff + block.length;
            w.seek(eocd.start + block.length + 16);
            byte[] patch = ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN)
                    .putInt((int) newCdOff).array();
            w.write(patch);
        }
        if (!apk.delete() || !tmp.renameTo(apk)) throw new IOException("替换签名产物失败");
    }

    // ==================================================================
    //  signed data = digests || certificates || additional attributes
    // ==================================================================
    private static byte[] buildSignedData(File apk, Eocd eocd, byte[] certDer) throws Exception {
        byte[] contentDigest = contentDigest(apk, eocd);

        byte[] digestElem = wrap(concat(int32(ALG_RSA_PKCS1_SHA256), wrap(contentDigest)));
        byte[] digestsField = seq(digestElem);
        byte[] certsField = seq(wrap(certDer));
        byte[] attrsField = seq();

        return concat(digestsField, certsField, attrsField);
    }

    private static byte[] buildBlock(byte[] signedData, KeyPair kp, X509Certificate cert)
            throws Exception {
        Signature s = Signature.getInstance("SHA256withRSA");
        s.initSign(kp.getPrivate());
        s.update(signedData);
        byte[] signature = s.sign();

        byte[] sigElem = wrap(concat(int32(ALG_RSA_PKCS1_SHA256), wrap(signature)));
        byte[] signaturesField = seq(sigElem);

        byte[] publicKey = kp.getPublic().getEncoded();   // SPKI DER
        byte[] signerPayload = concat(wrap(signedData), signaturesField, wrap(publicKey));
        byte[] v2Value = seq(wrap(signerPayload));

        byte[] pair = ByteBuffer.allocate(12 + v2Value.length).order(ByteOrder.LITTLE_ENDIAN)
                .putLong(4L + v2Value.length)
                .putInt(BLOCK_ID_V2)
                .put(v2Value)
                .array();

        // block = uint64 size + pair + uint64 size + magic
        long blockSize = pair.length + 8 + 16;
        ByteArrayOutputStream out = new ByteArrayOutputStream((int) blockSize + 8);
        out.write(ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
                .putLong(blockSize).array());
        out.write(pair);
        out.write(ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
                .putLong(blockSize).array());
        out.write(MAGIC);
        return out.toByteArray();
    }

    // ==================================================================
    //  内容摘要
    // ==================================================================
    private static byte[] contentDigest(File apk, Eocd eocd) throws Exception {
        MessageDigest top = MessageDigest.getInstance("SHA-256");
        ByteArrayOutputStream chunkDigests = new ByteArrayOutputStream();

        // 段1：ZIP 条目区 [0, cdOff)
        chunkDigests.write(chunksOf(apk, 0, eocd.cdOffset));
        // 段2：中央目录 [cdOff, eocd.start)
        chunkDigests.write(chunksOf(apk, eocd.cdOffset, eocd.start - eocd.cdOffset));
        // 段3：EOCD（含注释），原样（cdOffset 字段保持原值）
        chunkDigests.write(chunksOf(apk, eocd.start, eocd.length));

        byte[] all = chunkDigests.toByteArray();
        int count = all.length / 32;
        ByteBuffer head = ByteBuffer.allocate(5).order(ByteOrder.LITTLE_ENDIAN);
        head.put((byte) 0x5A);
        head.putInt(count);
        top.update(head.array());
        top.update(all);
        return top.digest();
    }

    /** 把 [start, start+len) 按 1MB 切块，返回拼接后的 32 字节块摘要 */
    private static byte[] chunksOf(File apk, long start, long len) throws Exception {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (RandomAccessFile r = new RandomAccessFile(apk, "r")) {
            byte[] buf = new byte[CHUNK_MAX];
            long pos = start;
            long end = start + len;
            while (pos < end) {
                int n = (int) Math.min(CHUNK_MAX, end - pos);
                r.seek(pos);
                r.readFully(buf, 0, n);

                ByteBuffer head = ByteBuffer.allocate(5).order(ByteOrder.LITTLE_ENDIAN);
                head.put((byte) 0xA5);
                head.putInt(n);

                md.reset();
                md.update(head.array());
                md.update(buf, 0, n);
                out.write(md.digest());

                pos += n;
            }
        }
        return out.toByteArray();
    }

    // ==================================================================
    //  EOCD
    // ==================================================================
    public static final class Eocd {
        public long start;      // EOCD 签名所在偏移
        public int length;      // 22 + comment 长度
        public long cdOffset;
        public long cdSize;
    }

    public static Eocd readEocd(File apk) throws IOException {
        try (RandomAccessFile r = new RandomAccessFile(apk, "r")) {
            long len = r.length();
            int scan = (int) Math.min(len, 65557);
            byte[] tail = new byte[scan];
            r.seek(len - scan);
            r.readFully(tail);
            for (int i = tail.length - 22; i >= 0; i--) {
                if (tail[i] == 0x50 && tail[i + 1] == 0x4B
                        && tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
                    int commentLen = (tail[i + 20] & 0xFF) | ((tail[i + 21] & 0xFF) << 8);
                    Eocd e = new Eocd();
                    e.start = len - scan + i;
                    e.length = 22 + commentLen;
                    e.cdSize = ByteBuffer.wrap(tail, i + 12, 4)
                            .order(ByteOrder.LITTLE_ENDIAN).getInt() & 0xFFFFFFFFL;
                    e.cdOffset = ByteBuffer.wrap(tail, i + 16, 4)
                            .order(ByteOrder.LITTLE_ENDIAN).getInt() & 0xFFFFFFFFL;
                    return e;
                }
            }
            throw new IOException("找不到 EOCD（不是合法 ZIP）");
        }
    }

    // ==================================================================
    //  编码工具
    // ==================================================================
    private static byte[] wrap(byte[] data) {
        return ByteBuffer.allocate(4 + data.length).order(ByteOrder.LITTLE_ENDIAN)
                .putInt(data.length).put(data).array();
    }

    /** length-prefixed sequence：元素已是 LP 形式 */
    private static byte[] seq(byte[]... elements) {
        int total = 0;
        for (byte[] e : elements) total += e.length;
        ByteBuffer b = ByteBuffer.allocate(4 + total).order(ByteOrder.LITTLE_ENDIAN);
        b.putInt(total);
        for (byte[] e : elements) b.put(e);
        return b.array();
    }

    private static byte[] int32(int v) {
        return ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(v).array();
    }

    private static byte[] concat(byte[]... arrs) {
        int total = 0;
        for (byte[] a : arrs) total += a.length;
        byte[] out = new byte[total];
        int o = 0;
        for (byte[] a : arrs) {
            System.arraycopy(a, 0, out, o, a.length);
            o += a.length;
        }
        return out;
    }

    private static byte[] readLpRaw(ByteBuffer b) {
        int len = b.getInt();
        byte[] out = new byte[len];
        b.get(out);
        return out;
    }

    private static void copy(RandomAccessFile r, RandomAccessFile w, long start, long len)
            throws IOException {
        r.seek(start);
        byte[] buf = new byte[1 << 16];
        long left = len;
        while (left > 0) {
            int n = (int) Math.min(buf.length, left);
            r.readFully(buf, 0, n);
            w.write(buf, 0, n);
            left -= n;
        }
    }
}