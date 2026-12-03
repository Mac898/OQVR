// SPDX-License-Identifier: GPL-3.0-or-later
//
// SHA-512 crypt ("$6$"), as glibc, musl, BusyBox and dropbear's crypt() read it. Written out here because Android
// ships no crypt(); the algorithm is Ulrich Drepper's "Unix crypt using SHA-256 and SHA-512" specification.
package org.openquestvr.userspace;

import java.nio.charset.Charset;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.security.SecureRandom;

public final class Sha512Crypt {
    static final String ALPHABET = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    static final int ROUNDS_MIN = 1000;
    static final int ROUNDS_MAX = 999999999;
    static final int ROUNDS_DEFAULT = 5000;
    static final int SALT_MAX = 16;
    private static final Charset UTF8 = Charset.forName("UTF-8");
    // Which digest bytes make up each group of four output characters.
    private static final int[] ORDER = {
        0, 21, 42, 22, 43, 1, 44, 2, 23, 3, 24, 45, 25, 46, 4, 47, 5, 26, 6, 27, 48, 28, 49, 7, 50, 8, 29,
        9, 30, 51, 31, 52, 10, 53, 11, 32, 12, 33, 54, 34, 55, 13, 56, 14, 35, 15, 36, 57, 37, 58, 16, 59, 17, 38,
        18, 39, 60, 40, 61, 19, 62, 20, 41,
    };

    private Sha512Crypt() {
    }

    // A new salt of SALT_MAX characters from the crypt alphabet.
    public static String newSalt(SecureRandom rng) {
        StringBuilder b = new StringBuilder(SALT_MAX);
        for (int i = 0; i < SALT_MAX; i++) {
            b.append(ALPHABET.charAt(rng.nextInt(ALPHABET.length())));
        }
        return b.toString();
    }

    // The crypt string of password with salt (at most SALT_MAX characters are used) and rounds. rounds <= 0 means
    // the default 5000, which the string then leaves out; any other value is clamped as crypt() does and written.
    public static String crypt(String password, String salt, int rounds) {
        boolean explicit = rounds > 0;
        int r = explicit ? Math.max(ROUNDS_MIN, Math.min(ROUNDS_MAX, rounds)) : ROUNDS_DEFAULT;
        byte[] p = password.getBytes(UTF8);
        byte[] s = (salt.length() > SALT_MAX ? salt.substring(0, SALT_MAX) : salt).getBytes(UTF8);
        MessageDigest md = sha512();

        md.update(p);
        md.update(s);
        md.update(p);
        byte[] alt = md.digest();

        md.update(p);
        md.update(s);
        int n;
        for (n = p.length; n > 64; n -= 64) {
            md.update(alt, 0, 64);
        }
        md.update(alt, 0, n);
        for (n = p.length; n > 0; n >>= 1) {
            if ((n & 1) != 0) {
                md.update(alt);
            } else {
                md.update(p);
            }
        }
        byte[] a = md.digest();

        for (int i = 0; i < p.length; i++) {
            md.update(p);
        }
        byte[] pSeq = repeat(md.digest(), p.length);

        for (int i = 0; i < 16 + (a[0] & 0xff); i++) {
            md.update(s);
        }
        byte[] sSeq = repeat(md.digest(), s.length);

        for (int i = 0; i < r; i++) {
            md.update((i & 1) != 0 ? pSeq : a);
            if (i % 3 != 0) {
                md.update(sSeq);
            }
            if (i % 7 != 0) {
                md.update(pSeq);
            }
            md.update((i & 1) != 0 ? a : pSeq);
            a = md.digest();
        }

        StringBuilder out = new StringBuilder("$6$");
        if (explicit) {
            out.append("rounds=").append(r).append('$');
        }
        out.append(new String(s, UTF8)).append('$');
        for (int i = 0; i < ORDER.length; i += 3) {
            b64(out, ((a[ORDER[i]] & 0xff) << 16) | ((a[ORDER[i + 1]] & 0xff) << 8) | (a[ORDER[i + 2]] & 0xff), 4);
        }
        b64(out, a[63] & 0xff, 2);
        java.util.Arrays.fill(p, (byte) 0);
        java.util.Arrays.fill(pSeq, (byte) 0);
        return out.toString();
    }

    private static MessageDigest sha512() {
        try {
            return MessageDigest.getInstance("SHA-512");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    // digest repeated to len bytes
    private static byte[] repeat(byte[] digest, int len) {
        byte[] out = new byte[len];
        for (int i = 0; i < len; i++) {
            out[i] = digest[i % digest.length];
        }
        return out;
    }

    private static void b64(StringBuilder out, int w, int chars) {
        for (int i = 0; i < chars; i++) {
            out.append(ALPHABET.charAt(w & 0x3f));
            w >>>= 6;
        }
    }
}
