// SPDX-License-Identifier: GPL-3.0-or-later
//
// The SSH settings for Linux, kept beside the other user settings (files/oqvr-user) and carried by UserBundle:
//   authorized_keys  the user's public keys (ed25519 only, the only kind the headset's dropbear takes), one per line,
//                    each with no-port-forwarding,no-agent-forwarding,no-X11-forwarding in front
//   host_ed25519     the headset's SSH host key in dropbear's format, made here once from SecureRandom; its public
//                    half is shown so the user can pin it on the PC (known_hosts)
//   ssh_from         extra source subnets allowed to connect, beside the subnet the headset leases: at most four
//                    A.B.C.D/N, one per line, checked with the rules oqvr-ssh applies on the headset (a subnet with no
//                    host bits, prefix 8..32, inside 10/8, 172.16/12 or 192.168/16, clear of the USB link 10.42.0.0/24)
// Without authorized_keys and host_ed25519 Linux starts no SSH server. Plain Java only (no Android classes), so the
// build's tests run it on the JDK.
package org.openquestvr.userspace;

import java.math.BigInteger;
import java.nio.charset.Charset;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

final class SshSettings {
    static final String FROM = "ssh_from";
    static final String KEYS = "authorized_keys";
    static final String HOST = "host_ed25519";
    static final int FROM_MAX = 4;
    static final int FROM_BYTES = 256;
    static final int KEYS_BYTES = 8192;
    static final String KEY_OPTIONS = "no-port-forwarding,no-agent-forwarding,no-X11-forwarding";
    static final String TYPE = "ssh-ed25519";
    private static final Charset A = Charset.forName("US-ASCII");

    private SshSettings() {
    }

    // --- ssh_from ---------------------------------------------------------------------------------------------------

    private static final String OCTET = "(25[0-5]|2[0-4][0-9]|1[0-9][0-9]|[1-9]?[0-9])";
    private static final String SUBNET_RE = OCTET + "(\\." + OCTET + "){3}/([89]|[12][0-9]|3[0-2])";

    // Why src cannot be an extra SSH source subnet, or null.
    static String refusal(String src) {
        if (!src.matches(SUBNET_RE)) {
            return src + " is not A.B.C.D/N with N 8..32";
        }
        int slash = src.indexOf('/');
        long a = ip4(src.substring(0, slash));
        int n = Integer.parseInt(src.substring(slash + 1));
        if ((a & mask(n)) != a) {
            return src + " has host bits set (not a subnet)";
        }
        if (!inside(a, n, ip4("10.0.0.0"), 8) && !inside(a, n, ip4("172.16.0.0"), 12)
                && !inside(a, n, ip4("192.168.0.0"), 16)) {
            return src + " is not inside 10.0.0.0/8, 172.16.0.0/12 or 192.168.0.0/16";
        }
        int m = Math.min(n, 24);
        if ((a & mask(m)) == (ip4("10.42.0.0") & mask(m))) {
            return src + " overlaps the USB link 10.42.0.0/24";
        }
        return null;
    }

    // The setting as typed (subnets separated by blanks, commas or new lines; empty: none) -> the file's text, one
    // subnet per line ("" for none). Throws with the reason when any word is refused.
    static String fromText(String text) throws IllegalArgumentException {
        List<String> words = new ArrayList<String>();
        for (String w : text.trim().split("[\\s,]+")) {
            if (!w.isEmpty()) {
                words.add(w);
            }
        }
        if (words.size() > FROM_MAX) {
            throw new IllegalArgumentException(words.size() + " subnets; at most " + FROM_MAX);
        }
        StringBuilder out = new StringBuilder();
        for (String w : words) {
            String why = refusal(w);
            if (why != null) {
                throw new IllegalArgumentException(why);
            }
            out.append(w).append('\n');
        }
        if (out.length() > FROM_BYTES) {
            throw new IllegalArgumentException("longer than " + FROM_BYTES + " bytes");
        }
        return out.toString();
    }

    private static long ip4(String q) {
        String[] p = q.split("\\.");
        return (Long.parseLong(p[0]) << 24) | (Long.parseLong(p[1]) << 16) | (Long.parseLong(p[2]) << 8)
                | Long.parseLong(p[3]);
    }

    private static long mask(int n) {
        return n == 0 ? 0 : (0xffffffffL << (32 - n)) & 0xffffffffL;
    }

    private static boolean inside(long a, int n, long b, int m) {
        return n >= m && (a & mask(m)) == (b & mask(m));
    }

    // --- authorized_keys --------------------------------------------------------------------------------------------

    // A public key file's text (OpenSSH's one-line form; blank and # lines skipped) -> authorized_keys with the
    // options in front of each key. Only ssh-ed25519 lines, each a well-formed 32-byte key; the comment is kept if it is
    // printable ASCII. Throws with the reason when a line is refused or there is no key.
    static String authorizedKeys(String text) throws IllegalArgumentException {
        StringBuilder out = new StringBuilder();
        int n = 0;
        String[] lines = text.split("\r?\n", -1);
        for (int i = 0; i < lines.length; i++) {
            String l = lines[i].trim();
            if (l.isEmpty() || l.startsWith("#")) {
                continue;
            }
            String[] w = l.split("[ \t]+", 3);
            if (!w[0].equals(TYPE)) {
                throw new IllegalArgumentException("line " + (i + 1) + ": not an ssh-ed25519 public key (the headset "
                        + "takes ed25519 keys only; give the .pub line itself, without options)");
            }
            byte[] blob = w.length >= 2 ? Bytes.unbase64(w[1]) : null;
            if (blob == null || pubFromBlob(blob) == null) {
                throw new IllegalArgumentException("line " + (i + 1) + ": the key is not well formed");
            }
            String comment = w.length == 3 ? w[2].trim() : "";
            if (!comment.matches("[ -~]*")) {
                throw new IllegalArgumentException("line " + (i + 1) + ": the comment is not printable ASCII");
            }
            out.append(KEY_OPTIONS).append(' ').append(TYPE).append(' ').append(Bytes.base64(blob));
            out.append(comment.isEmpty() ? "" : " " + comment).append('\n');
            n++;
        }
        if (n == 0) {
            throw new IllegalArgumentException("no ssh-ed25519 key in it");
        }
        if (out.length() > KEYS_BYTES) {
            throw new IllegalArgumentException("more than " + KEYS_BYTES + " bytes of keys");
        }
        return out.toString();
    }

    // The fingerprints of the keys in an authorized_keys text (as ssh-keygen -l prints them).
    static List<String> keyFingerprints(String authorizedKeys) {
        List<String> f = new ArrayList<String>();
        for (String l : authorizedKeys.split("\n")) {
            String[] w = l.split(" ");
            if (w.length >= 3 && w[1].equals(TYPE)) {
                byte[] blob = Bytes.unbase64(w[2]);
                if (blob != null) {
                    f.add(fingerprint(blob));
                }
            }
        }
        return f;
    }

    // --- the host key -----------------------------------------------------------------------------------------------

    // dropbear's ed25519 private key file: string "ssh-ed25519", uint32 64, the 32-byte seed, the 32-byte public key.
    static byte[] hostKeyFile(byte[] seed) {
        if (seed.length != 32) {
            throw new IllegalArgumentException("an ed25519 seed is 32 bytes");
        }
        byte[] pub = ed25519Public(seed);
        byte[] t = TYPE.getBytes(A);
        byte[] f = new byte[4 + t.length + 4 + 64];
        int p = putInt(f, 0, t.length);
        System.arraycopy(t, 0, f, p, t.length);
        p = putInt(f, p + t.length, 64);
        System.arraycopy(seed, 0, f, p, 32);
        System.arraycopy(pub, 0, f, p + 32, 32);
        return f;
    }

    static byte[] newHostKeyFile(SecureRandom rng) {
        byte[] seed = new byte[32];
        rng.nextBytes(seed);
        try {
            return hostKeyFile(seed);
        } finally {
            Arrays.fill(seed, (byte) 0);
        }
    }

    // The public key blob (string "ssh-ed25519", string pub) of a host key file, or null if it is not one.
    static byte[] hostPublicBlob(byte[] file) {
        byte[] t = TYPE.getBytes(A);
        if (file.length != 4 + t.length + 4 + 64 || getInt(file, 0) != t.length
                || !Arrays.equals(Arrays.copyOfRange(file, 4, 4 + t.length), t) || getInt(file, 4 + t.length) != 64) {
            return null;
        }
        int p = 4 + t.length + 4;
        byte[] seed = Arrays.copyOfRange(file, p, p + 32);
        byte[] pub = Arrays.copyOfRange(file, p + 32, p + 64);
        if (!Arrays.equals(ed25519Public(seed), pub)) {
            return null;
        }
        return blob(pub);
    }

    // "ssh-ed25519 AAAA..." for known_hosts.
    static String publicLine(byte[] blob) {
        return TYPE + " " + Bytes.base64(blob);
    }

    // SHA256:... as ssh-keygen -l prints it (unpadded base64 of the blob's sha256).
    static String fingerprint(byte[] blob) {
        String b = Bytes.base64(sha(blob, "SHA-256"));
        while (b.endsWith("=")) {
            b = b.substring(0, b.length() - 1);
        }
        return "SHA256:" + b;
    }

    static byte[] blob(byte[] pub) {
        byte[] t = TYPE.getBytes(A);
        byte[] b = new byte[4 + t.length + 4 + 32];
        int p = putInt(b, 0, t.length);
        System.arraycopy(t, 0, b, p, t.length);
        p = putInt(b, p + t.length, 32);
        System.arraycopy(pub, 0, b, p, 32);
        return b;
    }

    // The 32-byte key of a public key blob, or null if the blob is not exactly an ssh-ed25519 one.
    static byte[] pubFromBlob(byte[] b) {
        byte[] want = blob(new byte[32]);
        if (b.length != want.length || !Arrays.equals(Arrays.copyOfRange(b, 0, want.length - 32),
                Arrays.copyOfRange(want, 0, want.length - 32))) {
            return null;
        }
        return Arrays.copyOfRange(b, want.length - 32, want.length);
    }

    // --- Ed25519 public key from a seed (RFC 8032 5.1.5), on BigInteger: run once per host key, never for signing ---

    private static final BigInteger P = BigInteger.ONE.shiftLeft(255).subtract(BigInteger.valueOf(19));
    private static final BigInteger D = BigInteger.valueOf(-121665)
            .multiply(BigInteger.valueOf(121666).modInverse(P)).mod(P);
    private static final BigInteger[] B = {
        new BigInteger("15112221349535400772501151409588531511454012693041857206046113283949847762202"),
        new BigInteger("46316835694926478169428394003475163141307993866256225615783033603165251855960")};

    static byte[] ed25519Public(byte[] seed) {
        byte[] h = sha(seed, "SHA-512");
        h[0] &= (byte) 248;
        h[31] &= 127;
        h[31] |= 64;
        byte[] be = new byte[32];
        for (int i = 0; i < 32; i++) {
            be[i] = h[31 - i];
        }
        Arrays.fill(h, (byte) 0);
        BigInteger s = new BigInteger(1, be);
        Arrays.fill(be, (byte) 0);
        BigInteger[] r = {BigInteger.ZERO, BigInteger.ONE};
        BigInteger[] q = B;
        for (int i = 0; i < 255; i++) {
            if (s.testBit(i)) {
                r = add(r, q);
            }
            q = add(q, q);
        }
        byte[] y = r[1].toByteArray();
        byte[] out = new byte[32];
        for (int i = 0; i < 32 && i < y.length; i++) {
            out[i] = y[y.length - 1 - i];
        }
        if (r[0].testBit(0)) {
            out[31] |= (byte) 0x80;
        }
        return out;
    }

    // The twisted Edwards addition (a = -1), complete for this curve, so it also doubles.
    private static BigInteger[] add(BigInteger[] p, BigInteger[] q) {
        BigInteger x1x2 = p[0].multiply(q[0]).mod(P);
        BigInteger y1y2 = p[1].multiply(q[1]).mod(P);
        BigInteger t = D.multiply(x1x2).mod(P).multiply(y1y2).mod(P);
        BigInteger x = p[0].multiply(q[1]).add(p[1].multiply(q[0]))
                .multiply(BigInteger.ONE.add(t).modInverse(P)).mod(P);
        BigInteger y = y1y2.add(x1x2).multiply(BigInteger.ONE.subtract(t).mod(P).modInverse(P)).mod(P);
        return new BigInteger[] {x, y};
    }

    // --- small helpers ----------------------------------------------------------------------------------------------

    private static byte[] sha(byte[] b, String alg) {
        try {
            return MessageDigest.getInstance(alg).digest(b);
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(alg + " is missing", e);
        }
    }

    private static int putInt(byte[] b, int p, int v) {
        b[p] = (byte) (v >>> 24);
        b[p + 1] = (byte) (v >>> 16);
        b[p + 2] = (byte) (v >>> 8);
        b[p + 3] = (byte) v;
        return p + 4;
    }

    private static int getInt(byte[] b, int p) {
        return ((b[p] & 0xff) << 24) | ((b[p + 1] & 0xff) << 16) | ((b[p + 2] & 0xff) << 8) | (b[p + 3] & 0xff);
    }
}
