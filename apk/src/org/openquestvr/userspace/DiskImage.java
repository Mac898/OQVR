// SPDX-License-Identifier: GPL-3.0-or-later
//
// The disk inside Valve's download as a stream, and the partition the import reads. Two forms: the repair image for a
// USB stick (STEAMFRAME.img.bz2: the disk itself) and the one for a cable (steamframe-...-qdl-....tar.gz: lun0.img in
// a tar). The first reading is from the front; a further one goes from range to range where the form allows it (bzip2
// with its index) and otherwise starts at the front again. Nothing is ever written
// under a name from the archive. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.BufferedInputStream;
import java.io.EOFException;
import java.io.IOException;
import java.io.InputStream;
import java.util.zip.GZIPInputStream;

final class DiskImage {
    static final String PARTITION = "rootfs-A";
    static final String EXPECTED = "Expected Valve's Steam Frame image, steamframe-...img.bz2 or "
            + "steamframe-...-qdl-...tar.gz";
    private static final String TAR_ENTRY = "lun0.img";
    private static final int HEAD = 1 << 20;

    // The partition's bytes from its start, its place on the disk and its size.
    static final class Partition {
        final InputStream in;
        final long start;
        final long size;
        // Only the ranges asked for can be read, and skip() passes the rest at no cost.
        final boolean jumps;
        private final Bzip2.Index index;

        Partition(InputStream in, long start, long size, boolean jumps, Bzip2.Index index) {
            this.in = in;
            this.start = start;
            this.size = size;
            this.jumps = jumps;
            this.index = index;
        }

        // The partition again, after a whole reading of this one, for RANGES of it ({from, to}, rising, apart). RAW as
        // for open().
        Partition again(InputStream raw, int threads, long[][] ranges, Btrfs.Watch w) throws IOException {
            if (index == null || !index.covers(start + size)) {
                return open(raw, threads, w);
            }
            long[][] onDisk = new long[ranges.length][];
            for (int i = 0; i < ranges.length; i++) {
                onDisk[i] = new long[] {start + ranges[i][0], start + ranges[i][1]};
            }
            Bzip2 disk = new Bzip2(raw, threads, index, onDisk);
            try {
                disk.skip(start);
            } catch (IOException e) {
                disk.close();
                throw e;
            }
            return new Partition(disk, start, size, true, index);
        }
    }

    private DiskImage() {
    }

    // RAW: the downloaded file from its start. The caller closes what comes back, and with it RAW.
    static Partition open(InputStream raw, int threads, Btrfs.Watch w) throws IOException {
        BufferedInputStream b = new BufferedInputStream(raw, 1 << 16);
        b.mark(16);
        byte[] m = new byte[4];
        int n = some(b, m, 0, 4);
        b.reset();
        InputStream disk;
        if (n == 4 && m[0] == 'B' && m[1] == 'Z' && m[2] == 'h') {
            disk = new Bzip2(b, threads);
        } else if (n == 4 && (m[0] & 0xff) == 0x1f && (m[1] & 0xff) == 0x8b) {
            disk = tarEntry(new GZIPInputStream(b, 1 << 16));
        } else {
            throw new ImportRefused(EXPECTED + "; found a file that is neither bzip2 nor gzip (it starts with "
                    + Bytes.hex(java.util.Arrays.copyOf(m, Math.max(n, 0))) + ")");
        }
        try {
            return partition(disk, w);
        } catch (IOException e) {
            disk.close();
            throw e;
        } catch (RuntimeException e) {
            disk.close();
            throw e;
        }
    }

    // As many bytes as there are, up to LEN.
    static int some(InputStream in, byte[] b, int off, int len) throws IOException {
        int n = 0;
        while (n < len) {
            int k = in.read(b, off + n, len - n);
            if (k < 0) {
                break;
            }
            n += k;
        }
        return n;
    }

    static void full(InputStream in, byte[] b, int off, int len) throws IOException {
        if (some(in, b, off, len) < len) {
            throw new EOFException();
        }
    }

    private static void skip(InputStream in, long n) throws IOException {
        byte[] b = new byte[1 << 18];
        for (long left = n; left > 0; left -= Math.min(left, b.length)) {
            full(in, b, 0, (int) Math.min(left, b.length));
        }
    }

    // --- tar ----------------------------------------------------------------------------------------------------------

    // The stream at the content of the tar's lun0.img.
    private static InputStream tarEntry(InputStream in) throws IOException {
        byte[] h = new byte[512];
        StringBuilder found = new StringBuilder();
        long size = -1;
        String name = null;
        for (int i = 0; i < 1000; i++) {
            if (some(in, h, 0, 512) < 512) {
                if (i == 0) {
                    throw notTar();
                }
                throw new EOFException();
            }
            if (zero(h)) {
                break;
            }
            if (!checksum(h)) {
                if (i == 0) {
                    throw notTar();
                }
                throw new IOException("the tar is damaged");
            }
            int type = h[156];
            long len = number(h, 124, 12);
            if (type == 'x' || type == 'L') {
                // The next entry's size and name when its header cannot hold them.
                if (len > HEAD) {
                    throw new IOException("the tar is damaged");
                }
                byte[] ext = new byte[(int) len];
                full(in, ext, 0, ext.length);
                skip(in, pad(len));
                if (type == 'L') {
                    name = text(ext, 0, ext.length);
                } else {
                    String s = pax(ext, "size");
                    size = s == null ? -1 : Storage.number(s);
                    name = pax(ext, "path");
                    if (s != null && size < 0) {
                        throw new IOException("the tar is damaged");
                    }
                }
                continue;
            }
            String n = name != null ? name : text(h, 0, 100);
            len = size >= 0 ? size : len;
            name = null;
            size = -1;
            if (n.startsWith("./")) {
                n = n.substring(2);
            }
            if (n.equals(TAR_ENTRY) || n.endsWith("/" + TAR_ENTRY)) {
                if (type != '0' && type != 0) {
                    throw new ImportRefused(EXPECTED + "; found " + TAR_ENTRY + " in the tar, but not as a plain file");
                }
                return new Limited(in, len);
            }
            if (found.length() < 200) {
                found.append(found.length() == 0 ? "" : ", ").append(ImportRefused.shown(n));
            }
            skip(in, len);
            skip(in, pad(len));
        }
        throw new ImportRefused(EXPECTED + "; found a tar without " + TAR_ENTRY + " (it has " + found + ")");
    }

    private static ImportRefused notTar() {
        return new ImportRefused(EXPECTED + "; found a gzip file that is not a tar");
    }

    private static long pad(long n) {
        return -n & 511;
    }

    private static boolean zero(byte[] b) {
        for (byte x : b) {
            if (x != 0) {
                return false;
            }
        }
        return true;
    }

    private static boolean checksum(byte[] h) {
        int sum = 0;
        for (int i = 0; i < 512; i++) {
            sum += i >= 148 && i < 156 ? ' ' : h[i] & 0xff;
        }
        try {
            return number(h, 148, 8) == sum;
        } catch (IOException e) {
            return false;
        }
    }

    // A tar number: octal digits, or binary with the top bit set.
    private static long number(byte[] h, int off, int len) throws IOException {
        long v = 0;
        if ((h[off] & 0x80) != 0) {
            for (int i = off; i < off + len; i++) {
                int b = i == off ? h[i] & 0x7f : h[i] & 0xff;
                if (v >> 54 != 0) {
                    throw new IOException("the tar is damaged");
                }
                v = v << 8 | b;
            }
            return v;
        }
        String s = text(h, off, len).trim();
        if (!s.matches("[0-7]{0,12}")) {
            throw new IOException("the tar is damaged");
        }
        return s.isEmpty() ? 0 : Long.parseLong(s, 8);
    }

    // The bytes up to a zero byte, one character each.
    static String text(byte[] b, int off, int len) {
        StringBuilder s = new StringBuilder();
        for (int i = off; i < off + len && b[i] != 0; i++) {
            s.append((char) (b[i] & 0xff));
        }
        return s.toString();
    }

    // KEY's value in a pax header's "LENGTH KEY=VALUE\n" records, or null.
    private static String pax(byte[] b, String key) {
        for (String l : text(b, 0, b.length).split("\n")) {
            int sp = l.indexOf(' ');
            if (l.startsWith(key + "=", sp + 1)) {
                return l.substring(sp + 2 + key.length());
            }
        }
        return null;
    }

    // --- the partition table ------------------------------------------------------------------------------------------

    private static Partition partition(InputStream disk, Btrfs.Watch w) throws IOException {
        byte[] b = new byte[HEAD];
        int n = some(disk, b, 0, HEAD);
        if (n < HEAD) {
            throw new ImportRefused(EXPECTED + "; found a disk image of only " + n + " bytes");
        }
        for (int sector = 512; sector <= 4096; sector += 4096 - 512) {
            if (!text(b, sector, 8).equals("EFI PART")) {
                continue;
            }
            long table = Le.i64(b, sector + 72);
            int count = Le.i32(b, sector + 80);
            int size = Le.i32(b, sector + 84);
            if (table < 2 || table > HEAD / sector || count < 1 || count > 256 || size < 128 || size > 512
                    || table * sector + (long) count * size > HEAD) {
                throw new ImportRefused(EXPECTED + "; found a disk with a partition table out of the usual place");
            }
            StringBuilder names = new StringBuilder();
            for (int i = 0; i < count; i++) {
                int e = (int) table * sector + i * size;
                long from = Le.i64(b, e + 32);
                long to = Le.i64(b, e + 40);
                if (Le.i64(b, e) == 0 && Le.i64(b, e + 8) == 0) {
                    continue;
                }
                StringBuilder name = new StringBuilder();
                for (int k = e + 56; k < e + 128 && (b[k] | b[k + 1]) != 0; k += 2) {
                    name.append((char) (b[k] & 0xff | (b[k + 1] & 0xff) << 8));
                }
                if (!name.toString().equals(PARTITION)) {
                    names.append(names.length() == 0 ? "" : ", ").append(ImportRefused.shown(name.toString()));
                    continue;
                }
                if (from * sector < HEAD || to < from || to > 1L << 40) {
                    throw new ImportRefused("The partition " + PARTITION + " lies outside the disk");
                }
                long start = from * sector;
                long bytes = (to - from + 1) * sector;
                for (long at = HEAD; at < start; ) {
                    int k = (int) Math.min(start - at, HEAD);
                    full(disk, b, 0, k);
                    at += k;
                    w.at(at, start + bytes);
                }
                return new Partition(new Limited(disk, bytes), start, bytes, false,
                        disk instanceof Bzip2 ? ((Bzip2) disk).index : null);
            }
            throw new ImportRefused(EXPECTED + ", with a partition " + PARTITION + "; found a disk with "
                    + (names.length() == 0 ? "none" : names.toString()));
        }
        throw new ImportRefused(EXPECTED + "; found a disk image without a GPT partition table");
    }

    // The first SIZE bytes of a stream; its end before that is an error.
    private static final class Limited extends InputStream {
        private final InputStream in;
        private long left;

        Limited(InputStream in, long size) {
            this.in = in;
            left = size;
        }

        @Override
        public int read() throws IOException {
            byte[] b = new byte[1];
            return read(b, 0, 1) < 0 ? -1 : b[0] & 0xff;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            if (left == 0) {
                return -1;
            }
            int n = in.read(b, off, (int) Math.min(left, len));
            if (n < 0) {
                throw new EOFException();
            }
            left -= n;
            return n;
        }

        @Override
        public void close() throws IOException {
            in.close();
        }
    }
}
