// SPDX-License-Identifier: GPL-3.0-or-later
//
// The headset's own firmware and calibration for Linux: the files collect.sh copied (as root, read through Android's
// mounts) into the app's private storage, packed as one plain newc cpio archive. The launch stages it as the loader's
// extra file (/data/local/tmp/qkx-user.cpio); the loader maps it beside the APK and Linux's bring-up (stage `files`)
// checks its sha256 against the handoff manifest, every member name and type, and each firmware file against the
// APK's list of the firmware the image was tested with before it uses any of it.
//
// Members, in sorted order: firmware/NAME (NAME = the path under the kernel's firmware directory) and persist/PATH
// (PATH = the path under Android's /persist), directories 0700 and files 0600, owned by root, then zeros to a 4 KiB
// multiple of at least 8 KiB (never small enough for f2fs to keep inline). Names are limited to
// [A-Za-z0-9._-] parts; nothing else (no links, no devices) is taken. At most MAX_BYTES and MAX_MEMBERS, the limits
// Linux and the loader apply. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.Charset;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;

final class UserFiles {
    static final String NAME = "user-files.cpio";
    static final long MAX_BYTES = 64L << 20;
    static final int MAX_MEMBERS = 512;
    static final long MIN_BYTES = 8192;
    static final String[] TOPS = {"firmware", "persist"};
    static final Pattern PART = Pattern.compile("[A-Za-z0-9._-]+");
    static final int S_IFDIR = 0040000, S_IFREG = 0100000;

    static final class Result {
        final long size;
        final String sha256;
        final int files;

        Result(long size, String sha256, int files) {
            this.size = size;
            this.sha256 = sha256;
            this.files = files;
        }
    }

    private UserFiles() {
    }

    static boolean nameOk(String rel) {
        String[] parts = rel.split("/", -1);
        if (parts.length < 2) {
            return false;
        }
        boolean top = false;
        for (String t : TOPS) {
            top |= parts[0].equals(t);
        }
        if (!top) {
            return false;
        }
        for (String p : parts) {
            if (!PART.matcher(p).matches() || p.equals(".") || p.equals("..")) {
                return false;
            }
        }
        return true;
    }

    // The archive of src's firmware/ and persist/ trees into out (replaced). Returns null if there is nothing to
    // carry. Refuses (IOException) a name or a file type outside the rules, or an archive over the limits.
    static Result build(File src, File out) throws IOException {
        List<String> dirs = new ArrayList<String>();
        List<String> files = new ArrayList<String>();
        for (String t : TOPS) {
            walk(new File(src, t), t, dirs, files);
        }
        if (files.isEmpty()) {
            return null;
        }
        if (dirs.size() + files.size() > MAX_MEMBERS) {
            throw new IOException("more than " + MAX_MEMBERS + " collected files and directories");
        }
        List<String> all = new ArrayList<String>(dirs);
        all.addAll(files);
        Collections.sort(all);
        MessageDigest md;
        try {
            md = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        File tmp = new File(out.getPath() + ".new");
        CountingOut o = new CountingOut(new FileOutputStream(tmp), md);
        try {
            tmp.setReadable(false, false);
            tmp.setWritable(false, false);
            tmp.setReadable(true, true);
            tmp.setWritable(true, true);
            int ino = 1;
            for (String rel : all) {
                File f = new File(src, rel);
                boolean dir = dirs.contains(rel);
                long len = dir ? 0 : f.length();
                header(o, ino++, rel, dir ? S_IFDIR | 0700 : S_IFREG | 0600, len);
                if (!dir) {
                    copy(f, len, o);
                    pad(o);
                }
                if (o.n > MAX_BYTES) {
                    throw new IOException("the collected files are over " + (MAX_BYTES >> 20) + " MiB");
                }
            }
            header(o, 0, "TRAILER!!!", 0, 0);
            // Zeros to a 4 KiB multiple, at least MIN_BYTES: a file that small could be kept inline in f2fs's inode,
            // which the loader refuses (its blocks must be mappable).
            while (o.n % 4096 != 0 || o.n < MIN_BYTES) {
                o.write(0);
            }
            if (o.n > MAX_BYTES) {
                throw new IOException("the collected files are over " + (MAX_BYTES >> 20) + " MiB");
            }
            o.flush();
            ((FileOutputStream) o.out).getFD().sync();
        } catch (IOException e) {
            o.close();
            tmp.delete();
            throw e;
        }
        o.close();
        if (!tmp.renameTo(out)) {
            tmp.delete();
            throw new IOException("cannot write " + out.getName());
        }
        StringBuilder s = new StringBuilder();
        for (byte b : md.digest()) {
            s.append(String.format(Locale.ROOT, "%02x", b & 0xff));
        }
        return new Result(out.length(), s.toString(), files.size());
    }

    private static void walk(File f, String rel, List<String> dirs, List<String> files) throws IOException {
        if (!f.exists()) {
            return;
        }
        if (f.isDirectory()) {
            if (!rel.contains("/")) {
                dirs.add(rel);
            } else if (nameOk(rel) && f.getCanonicalFile().equals(
                    new File(f.getParentFile().getCanonicalFile(), f.getName()))) {
                dirs.add(rel);
            } else {
                throw new IOException("collected name refused: " + rel);
            }
            String[] kids = f.list();
            if (kids == null) {
                throw new IOException("cannot list " + rel);
            }
            for (String k : kids) {
                walk(new File(f, k), rel + "/" + k, dirs, files);
            }
            return;
        }
        // A symbolic link resolves elsewhere than its parent directory: refused.
        File real = new File(f.getParentFile().getCanonicalFile(), f.getName());
        if (!f.isFile() || !f.getCanonicalFile().equals(real) || !nameOk(rel)) {
            throw new IOException("collected file refused: " + rel);
        }
        files.add(rel);
    }

    private static void header(OutputStream o, int ino, String name, int mode, long len) throws IOException {
        byte[] n = (name + "\0").getBytes(Charset.forName("US-ASCII"));
        int[] fields = {ino, mode, 0, 0, (mode & S_IFDIR) != 0 ? 2 : 1, 0, (int) len, 0, 0, 0, 0, n.length, 0};
        StringBuilder h = new StringBuilder("070701");
        for (int f : fields) {
            h.append(String.format(Locale.ROOT, "%08x", f));
        }
        o.write(h.toString().getBytes(Charset.forName("US-ASCII")));
        o.write(n);
        pad(o);
    }

    private static void pad(OutputStream o) throws IOException {
        while (((CountingOut) o).n % 4 != 0) {
            o.write(0);
        }
    }

    private static void copy(File f, long len, OutputStream o) throws IOException {
        InputStream in = new FileInputStream(f);
        try {
            byte[] buf = new byte[65536];
            long left = len;
            int n;
            while (left > 0 && (n = in.read(buf, 0, (int) Math.min(buf.length, left))) > 0) {
                o.write(buf, 0, n);
                left -= n;
            }
            if (left != 0 || in.read() >= 0) {
                throw new IOException(f.getName() + " changed while it was packed");
            }
        } finally {
            in.close();
        }
    }

    // Counts the bytes written and feeds the digest.
    private static final class CountingOut extends OutputStream {
        final OutputStream out;
        final MessageDigest md;
        long n;

        CountingOut(OutputStream out, MessageDigest md) {
            this.out = out;
            this.md = md;
        }

        @Override
        public void write(int b) throws IOException {
            out.write(b);
            md.update((byte) b);
            n++;
        }

        @Override
        public void write(byte[] b, int off, int len) throws IOException {
            out.write(b, off, len);
            md.update(b, off, len);
            n += len;
        }

        @Override
        public void flush() throws IOException {
            out.flush();
        }

        @Override
        public void close() throws IOException {
            out.close();
        }
    }
}
