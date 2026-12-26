// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading, hashing and storing small files, hex and base64, and an exception in words. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Locale;

final class Bytes {
    private Bytes() {
    }

    // All of IN, which is closed; an IOException when it is more than MAX bytes.
    static byte[] read(InputStream in, int max) throws IOException {
        try {
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            byte[] buf = new byte[65536];
            int n;
            while ((n = in.read(buf)) > 0) {
                o.write(buf, 0, n);
                if (o.size() > max) {
                    throw new IOException("larger than " + max + " bytes");
                }
            }
            return o.toByteArray();
        } finally {
            in.close();
        }
    }

    // The file F, or null when it is not there, not readable or more than MAX bytes.
    static byte[] file(File f, int max) {
        if (!f.isFile() || f.length() > max) {
            return null;
        }
        try {
            return read(new FileInputStream(f), max);
        } catch (IOException e) {
            return null;
        }
    }

    static String sha256(byte[] b) {
        try {
            return hex(MessageDigest.getInstance("SHA-256").digest(b));
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);        // every Java has it
        }
    }

    static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) {
            s.append(String.format(Locale.ROOT, "%02x", x & 0xff));
        }
        return s.toString();
    }

    // Base64 with padding (RFC 4648), here because the Android platform this builds against has no java.util.Base64.
    private static final String B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

    static String base64(byte[] b) {
        StringBuilder s = new StringBuilder((b.length + 2) / 3 * 4);
        for (int i = 0; i < b.length; i += 3) {
            int n = (b[i] & 0xff) << 16 | (i + 1 < b.length ? (b[i + 1] & 0xff) << 8 : 0)
                    | (i + 2 < b.length ? b[i + 2] & 0xff : 0);
            s.append(B64.charAt(n >> 18 & 63)).append(B64.charAt(n >> 12 & 63))
                    .append(i + 1 < b.length ? B64.charAt(n >> 6 & 63) : '=')
                    .append(i + 2 < b.length ? B64.charAt(n & 63) : '=');
        }
        return s.toString();
    }

    // The bytes of S, or null when S is not exactly what base64() gives for some bytes.
    static byte[] unbase64(String s) {
        if (s.length() % 4 != 0) {
            return null;
        }
        int pad = s.endsWith("==") ? 2 : s.endsWith("=") ? 1 : 0;
        byte[] out = new byte[s.length() / 4 * 3 - pad];
        int o = 0;
        for (int i = 0; i < s.length(); i += 4) {
            int n = 0;
            for (int j = 0; j < 4; j++) {
                n = n << 6 | Math.max(B64.indexOf(s.charAt(i + j)), 0);
            }
            for (int k = 0; k < 3 && o < out.length; k++) {
                out[o++] = (byte) (n >> (16 - 8 * k));
            }
        }
        return base64(out).equals(s) ? out : null;
    }

    // DATA as DIR/NAME, readable and writable by this app only: synced under another name, then renamed over the old
    // file, so a stop part-way or a full storage leaves the old one whole.
    static void store(File dir, String name, byte[] data) throws IOException {
        if (!dir.isDirectory() && !dir.mkdirs() && !dir.isDirectory()) {
            throw new IOException("cannot create " + dir);
        }
        File tmp = new File(dir, name + ".tmp");
        tmp.delete();
        boolean done = false;
        try {
            FileOutputStream out = new FileOutputStream(tmp);
            try {
                tmp.setReadable(false, false);
                tmp.setWritable(false, false);
                tmp.setExecutable(false, false);
                tmp.setReadable(true, true);
                tmp.setWritable(true, true);
                out.write(data);
                out.getFD().sync();
            } finally {
                out.close();
            }
            done = tmp.renameTo(new File(dir, name));
            if (!done) {
                throw new IOException("cannot replace " + name);
            }
        } finally {
            if (!done) {
                tmp.delete();
            }
        }
    }

    // F copied into DIR under its own name, whole or not at all: written as NAME.tmp and renamed, so a full storage
    // leaves no cut-off file that looks like a report.
    static File copy(File f, File dir) throws IOException {
        File to = new File(dir, f.getName());
        File tmp = new File(dir, f.getName() + ".tmp");
        boolean done = false;
        try {
            InputStream in = new FileInputStream(f);
            try {
                FileOutputStream o = new FileOutputStream(tmp);
                try {
                    byte[] b = new byte[65536];
                    int n;
                    while ((n = in.read(b)) > 0) {
                        o.write(b, 0, n);
                    }
                    o.getFD().sync();
                } finally {
                    o.close();
                }
            } finally {
                in.close();
            }
            done = tmp.renameTo(to);
            if (!done) {
                throw new IOException("cannot replace " + to.getName());
            }
        } finally {
            if (!done) {
                tmp.delete();
            }
        }
        return to;
    }

    // Why E happened, for a person: a full storage in plain words, never "null".
    static String why(Throwable e) {
        String m = e.getMessage();
        if (m == null || m.isEmpty()) {
            return e.getClass().getSimpleName();
        }
        return full(e) ? "Android's storage is full (" + m + ")" : m;
    }

    // Whether E is a write that found the storage full (Android names the error ENOSPC, the JDK only in words).
    static boolean full(Throwable e) {
        for (Throwable t = e; t != null; t = t.getCause()) {
            String m = t.getMessage();
            if (m != null && (m.contains("ENOSPC") || m.contains("No space left on device"))) {
                return true;
            }
        }
        return false;
    }
}
