// SPDX-License-Identifier: GPL-3.0-or-later
//
// The headset's pairing key for the WiVRn streaming client, kept beside the other user settings (files/oqvr-user,
// readable by this app only) and carried to Linux by UserBundle as wivrn_key. The client on Linux reads it as its
// config directory's private_key.pem: an X448 private key in PEM (PKCS#8, "BEGIN PRIVATE KEY"), the kind the client
// makes itself when it has none. Made here once from SecureRandom, so a PC server that paired this headset with a PIN
// knows it again on every launch; "forget pairing" makes a new one (every server then asks for a PIN again).
// Nothing about it is shown or logged, not even its public half: the report redacts the key's encodings and the
// public key's (secrets). Plain Java only (no Android classes), so the build's tests run it on the JDK.
package org.openquestvr.userspace;

import java.math.BigInteger;
import java.nio.charset.Charset;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

final class WivrnKey {
    static final String FILE = "wivrn_key";
    static final int BYTES = 1024;
    static final int LEN = 56;
    static final String BEGIN = "-----BEGIN PRIVATE KEY-----";
    static final String END = "-----END PRIVATE KEY-----";
    // PKCS#8 PrivateKeyInfo for X448 (RFC 8410): version 0, algorithm 1.3.101.111, an OCTET STRING holding the
    // 56-byte key as an OCTET STRING.
    private static final byte[] PRIV_PREFIX = hexBytes("3046020100300506032b656f043a0438");
    // SubjectPublicKeyInfo for X448: algorithm 1.3.101.111, a BIT STRING of the 56-byte public key.
    private static final byte[] PUB_PREFIX = hexBytes("3042300506032b656f033900");
    private static final Charset A = Charset.forName("US-ASCII");

    private WivrnKey() {
    }

    // A new key file (PEM text, as OpenSSL writes it: 64-character lines).
    static byte[] newKeyFile(SecureRandom rng) {
        byte[] k = new byte[LEN];
        rng.nextBytes(k);
        byte[] f = keyFile(k);
        Arrays.fill(k, (byte) 0);
        return f;
    }

    static byte[] keyFile(byte[] priv) {
        return pem(BEGIN, END, concat(PRIV_PREFIX, priv)).getBytes(A);
    }

    // The 56-byte private key of a key file, or null when the file is not exactly such a PEM key.
    static byte[] privateKey(byte[] file) {
        if (file == null || file.length > BYTES) {
            return null;
        }
        String[] lines = new String(file, A).split("\n", -1);
        if (lines.length < 3 || !lines[0].equals(BEGIN)) {
            return null;
        }
        StringBuilder b = new StringBuilder();
        int i = 1;
        for (; i < lines.length && !lines[i].equals(END); i++) {
            b.append(lines[i]);
        }
        if (i >= lines.length || !(i == lines.length - 1 || (i == lines.length - 2 && lines[i + 1].isEmpty()))) {
            return null;
        }
        byte[] der = SshSettings.base64Decode(b.toString());
        if (der == null || der.length != PRIV_PREFIX.length + LEN
                || !Arrays.equals(Arrays.copyOf(der, PRIV_PREFIX.length), PRIV_PREFIX)) {
            return null;
        }
        return Arrays.copyOfRange(der, PRIV_PREFIX.length, der.length);
    }

    // The exact strings a report must not contain for this key file: the private key's base64 (whole and per PEM
    // line), its raw bytes in hex and base64, and the same for the public key (computed here, never shown).
    static List<String> secrets(byte[] file) {
        List<String> s = new ArrayList<String>();
        byte[] priv = privateKey(file);
        if (priv == null) {
            return s;
        }
        addEncodings(s, concat(PRIV_PREFIX, priv), priv);
        byte[] pub = x448(priv, BASE);
        addEncodings(s, concat(PUB_PREFIX, pub), pub);
        Arrays.fill(priv, (byte) 0);
        return s;
    }

    private static void addEncodings(List<String> s, byte[] der, byte[] raw) {
        String b = SshSettings.base64(der);
        s.add(b);
        for (int i = 0; i < b.length(); i += 64) {
            s.add(b.substring(i, Math.min(b.length(), i + 64)));
        }
        s.add(WifiCredential.hex(raw));
        s.add(SshSettings.base64(raw));
    }

    static String publicPem(byte[] priv) {
        return pem("-----BEGIN PUBLIC KEY-----", "-----END PUBLIC KEY-----", concat(PUB_PREFIX, x448(priv, BASE)));
    }

    private static String pem(String begin, String end, byte[] der) {
        String b = SshSettings.base64(der);
        StringBuilder out = new StringBuilder(begin).append('\n');
        for (int i = 0; i < b.length(); i += 64) {
            out.append(b, i, Math.min(b.length(), i + 64)).append('\n');
        }
        return out.append(end).append('\n').toString();
    }

    // --- X448 (RFC 7748 section 5), on BigInteger: run for the report's redaction list and the tests only ---

    private static final BigInteger P = BigInteger.ONE.shiftLeft(448).subtract(BigInteger.ONE.shiftLeft(224))
            .subtract(BigInteger.ONE);
    private static final BigInteger A24 = BigInteger.valueOf(39081);
    static final byte[] BASE = new byte[LEN];

    static {
        BASE[0] = 5;
    }

    static byte[] x448(byte[] scalar, byte[] u) {
        byte[] k = scalar.clone();
        k[0] &= (byte) 252;
        k[LEN - 1] |= (byte) 128;
        BigInteger kk = le(k);
        Arrays.fill(k, (byte) 0);
        BigInteger x1 = le(u).mod(P);
        BigInteger x2 = BigInteger.ONE, z2 = BigInteger.ZERO, x3 = x1, z3 = BigInteger.ONE;
        boolean swap = false;
        for (int t = 447; t >= 0; t--) {
            boolean kt = kk.testBit(t);
            if (swap != kt) {
                BigInteger x = x2; x2 = x3; x3 = x;
                BigInteger z = z2; z2 = z3; z3 = z;
            }
            swap = kt;
            BigInteger a = x2.add(z2).mod(P), aa = a.multiply(a).mod(P);
            BigInteger b = x2.subtract(z2).mod(P), bb = b.multiply(b).mod(P);
            BigInteger e = aa.subtract(bb).mod(P);
            BigInteger c = x3.add(z3).mod(P), d = x3.subtract(z3).mod(P);
            BigInteger da = d.multiply(a).mod(P), cb = c.multiply(b).mod(P);
            BigInteger s = da.add(cb).mod(P), m = da.subtract(cb).mod(P);
            x3 = s.multiply(s).mod(P);
            z3 = x1.multiply(m.multiply(m)).mod(P);
            x2 = aa.multiply(bb).mod(P);
            z2 = e.multiply(aa.add(A24.multiply(e))).mod(P);
        }
        if (swap) {
            x2 = x3;
            z2 = z3;
        }
        BigInteger r = x2.multiply(z2.modPow(P.subtract(BigInteger.valueOf(2)), P)).mod(P);
        byte[] out = new byte[LEN];
        byte[] be = r.toByteArray();
        for (int i = 0; i < LEN && i < be.length; i++) {
            out[i] = be[be.length - 1 - i];
        }
        return out;
    }

    private static BigInteger le(byte[] b) {
        byte[] be = new byte[b.length];
        for (int i = 0; i < b.length; i++) {
            be[i] = b[b.length - 1 - i];
        }
        return new BigInteger(1, be);
    }

    private static byte[] concat(byte[] a, byte[] b) {
        byte[] r = Arrays.copyOf(a, a.length + b.length);
        System.arraycopy(b, 0, r, a.length, b.length);
        return r;
    }

    static byte[] hexBytes(String h) {
        byte[] r = new byte[h.length() / 2];
        for (int i = 0; i < r.length; i++) {
            r[i] = (byte) Integer.parseInt(h.substring(2 * i, 2 * i + 2), 16);
        }
        return r;
    }
}
