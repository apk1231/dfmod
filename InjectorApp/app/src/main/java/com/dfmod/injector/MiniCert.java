package com.dfmod.injector;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.Signature;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.interfaces.RSAPublicKey;

/**
 * 手写 DER 的自签 X.509 v3 证书生成器。
 *
 * 为什么不用 BouncyCastle：Android 内置的是裁剪版 BC，没有
 * X509V3CertificateGenerator；引完整 BC 会和系统 provider 冲突。
 * 这里只需要一个能被 CertificateFactory 解析、能进 APK v2 签名块
 * 的证书，DER 手写 ~150 行就够了。
 */
public final class MiniCert {

    private MiniCert() {}

    /** 生成 RSA-2048 密钥对 + 自签证书（每次启动重新生成即可） */
    public static KeyPair newKeyPair() throws Exception {
        KeyPairGenerator kg = KeyPairGenerator.getInstance("RSA");
        kg.initialize(2048);
        return kg.generateKeyPair();
    }

    public static X509Certificate selfSign(KeyPair kp) throws Exception {
        RSAPublicKey pub = (RSAPublicKey) kp.getPublic();

        byte[] algSha256Rsa = seq(oid("1.2.840.113549.1.1.11"), derNull());
        byte[] algRsa = seq(oid("1.2.840.113549.1.1.1"), derNull());
        byte[] name = seq(set(seq(oid("2.5.4.3"), utf8("DFMod"))));
        byte[] validity = seq(utctime("250101000000Z"), utctime("351231235959Z"));
        byte[] spki = seq(algRsa, bitStr(rsaPublicKeyDer(pub)));

        byte[] tbs = seq(
                ctx(0xA0, integer(2)),      // version v3
                integer(1),                 // serialNumber
                algSha256Rsa,               // signature algorithm
                name,                       // issuer
                validity,
                name,                       // subject
                spki                        // subjectPublicKeyInfo
        );

        Signature s = Signature.getInstance("SHA256withRSA");
        s.initSign(kp.getPrivate());
        s.update(tbs);
        byte[] sig = s.sign();

        byte[] der = seq(tbs, algSha256Rsa, bitStr(sig));
        CertificateFactory cf = CertificateFactory.getInstance("X.509");
        return (X509Certificate) cf.generateCertificate(new ByteArrayInputStream(der));
    }

    // ==================================================================
    //  DER 编码
    // ==================================================================
    private static byte[] der(int tag, byte[] content) {
        ByteArrayOutputStream b = new ByteArrayOutputStream(content.length + 8);
        b.write(tag);
        int len = content.length;
        if (len < 0x80) {
            b.write(len);
        } else {
            int n = (32 - Integer.numberOfLeadingZeros(len) + 7) / 8;
            b.write(0x80 | n);
            for (int i = n - 1; i >= 0; i--) b.write((len >>> (i * 8)) & 0xFF);
        }
        b.write(content, 0, content.length);
        return b.toByteArray();
    }

    private static byte[] seq(byte[]... items) {
        return der(0x30, concat(items));
    }

    private static byte[] set(byte[]... items) {
        return der(0x31, concat(items));
    }

    private static byte[] ctx(int tag, byte[] content) {
        return der(tag, content);
    }

    private static byte[] derNull() {
        return new byte[]{0x05, 0x00};
    }

    private static byte[] bitStr(byte[] data) {
        byte[] body = new byte[data.length + 1];
        body[0] = 0;   // unused bits
        System.arraycopy(data, 0, body, 1, data.length);
        return der(0x03, body);
    }

    private static byte[] integer(long v) {
        return integer(BigInteger.valueOf(v));
    }

    private static byte[] integer(BigInteger v) {
        return der(0x02, v.toByteArray());
    }

    private static byte[] utf8(String s) {
        return der(0x0C, s.getBytes(StandardCharsets.UTF_8));
    }

    private static byte[] utctime(String s) {
        return der(0x17, s.getBytes(StandardCharsets.US_ASCII));
    }

    /** OID 点分十进制 -> DER OBJECT IDENTIFIER */
    private static byte[] oid(String dotted) {
        String[] p = dotted.split("\\.");
        ByteArrayOutputStream body = new ByteArrayOutputStream(16);
        int first = Integer.parseInt(p[0]) * 40 + Integer.parseInt(p[1]);
        body.write(first);
        for (int i = 2; i < p.length; i++) {
            long v = Long.parseLong(p[i]);
            if (v == 0) {
                body.write(0);
                continue;
            }
            byte[] tmp = new byte[10];
            int n = 0;
            while (v > 0) {
                tmp[n++] = (byte) (v & 0x7F);
                v >>>= 7;
            }
            for (int j = n - 1; j >= 0; j--) {
                body.write(tmp[j] | (j == 0 ? 0x00 : 0x80));
            }
        }
        byte[] arr = body.toByteArray();
        return der(0x06, arr);
    }

    /** RSAPublicKey ::= SEQUENCE { modulus INTEGER, publicExponent INTEGER } */
    private static byte[] rsaPublicKeyDer(RSAPublicKey pub) {
        return seq(integer(pub.getModulus()), integer(pub.getPublicExponent()));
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
}