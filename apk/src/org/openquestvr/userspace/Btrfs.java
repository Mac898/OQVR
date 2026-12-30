// SPDX-License-Identifier: GPL-3.0-or-later
//
// Files out of a btrfs filesystem that can only be read forwards. The first reading (readTrees) keeps every
// tree block it passes: they carry the filesystem's id, their own address, generation and checksum, so they are known
// without a map. The trees then say where a file's data is (missing), and a further reading (fetch) keeps that data.
// Both go into scratch files without a name, which are gone when the process is. Read only, one device, one copy or
// DUP; CRC-32C checksums, on every tree block and on every sector of data. Compression: none, zlib, LZO, zstd.
//
// The image is not trusted. A block's key must be the one its parent names and keys must rise, so a tree cannot loop;
// counts, sizes and offsets are checked where they are read, and an ArrayIndexOutOfBoundsException is only the last
// net (SteamVrImport reports it as damage). Plain Java: tested on the JDK. Format: the kernel's btrfs_tree.h.
package org.openquestvr.userspace;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.RandomAccessFile;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

final class Btrfs {
    // What the readings report to, and what may stop them.
    interface Watch {
        // DONE of ALL bytes of a reading passed; throws to stop.
        void at(long done, long all) throws IOException;

        // Before BYTES more go to the scratch files: throws when they do not fit.
        void room(long bytes) throws IOException;
    }

    static final int DIR = 0040000;
    static final int REGULAR = 0100000;
    static final int LINK = 0120000;
    private static final int TYPE = 0170000;

    private static final int CHUNK_BYTES = 1 << 20;
    private static final int NODE_MAX = 1 << 16;
    // A compressed extent holds at most this much, packed and unpacked.
    private static final int EXTENT_MAX = 1 << 17;
    private static final long TREES_MAX = 4L << 30;
    private static final int CACHE = 512;

    private static final int INODE_ITEM = 1;
    private static final int DIR_ITEM = 84;
    private static final int DIR_INDEX = 96;
    private static final int EXTENT_DATA = 108;
    private static final int EXTENT_CSUM = 128;
    private static final int ROOT_ITEM = 132;
    private static final int CHUNK_ITEM = 228;
    private static final int NODATASUM = 1;
    // Features that change nothing here or are handled: mixed backrefs, default subvolume, mixed groups, LZO, zstd,
    // big metadata, extended inode refs, skinny metadata, no holes, metadata uuid.
    private static final long FEATURES = 0x77f;

    private static IOException bad(String what) {
        return new IOException("the image's filesystem is damaged (" + what + ")");
    }

    // A tree: its top block, as its parent names it.
    private static final class Tree {
        final long at;
        final long generation;
        final int level;

        Tree(long at, long generation, int level) {
            this.at = at;
            this.generation = generation;
            this.level = level;
        }
    }

    private interface Items {
        // One item: its key's object, type and offset, and its data in B.
        void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException;
    }

    // A file, directory or symlink.
    static final class Inode {
        private final Tree tree;
        private final long number;
        final int mode;
        final long size;
        private final boolean sums;
        private List<Extent> extents;

        private Inode(Tree tree, long number, int mode, long size, boolean sums) {
            this.tree = tree;
            this.number = number;
            this.mode = mode;
            this.size = size;
            this.sums = sums;
        }

        boolean is(int type) {
            return (mode & TYPE) == type;
        }
    }

    // SIZE bytes of a file at AT: data in the tree (INLINE), or SPAN bytes of what is unpacked from the disk's PACKED
    // bytes at logical address DISK, from FROM on. DISK 0: zeros.
    private static final class Extent {
        long at;
        long size;
        int packing;
        byte[] inline;
        long disk;
        long packed;
        long from;
        int unpacked;
    }

    // Wanted data, by logical address: where it is in the partition and, once fetched, in the scratch file.
    private static final class Piece {
        long start;
        long end;
        long physical;
        boolean sums;
        long kept = -1;
    }

    private final RandomAccessFile treeFile;
    private final RandomAccessFile dataFile;
    private long treeBytes;
    private long dataBytes;
    // Logical address of a tree block: its place in treeFile and its generation.
    private final Map<Long, long[]> blocks = new HashMap<Long, long[]>();
    private final Map<Long, byte[]> cache = new LinkedHashMap<Long, byte[]>(CACHE, 0.75f, true) {
        private static final long serialVersionUID = 1;

        @Override
        protected boolean removeEldestEntry(Map.Entry<Long, byte[]> e) {
            return size() > CACHE;
        }
    };

    private long partition;
    private int node;
    private int sector;
    private byte[] id;
    private Tree roots;
    private Tree chunkTree;
    private Tree sumTree;
    // Logical start of a chunk: length, physical start.
    private final TreeMap<Long, long[]> chunks = new TreeMap<Long, long[]>();
    private final TreeMap<Long, Piece> pieces = new TreeMap<Long, Piece>();

    private final Zstd zstd = new Zstd();
    private final byte[] unpacked = new byte[EXTENT_MAX];
    private Extent unpackedOf;

    // DIR: where the two scratch files are made; their names are removed at once.
    Btrfs(File dir) throws IOException {
        treeFile = nameless(new File(dir, "trees"));
        dataFile = nameless(new File(dir, "data"));
    }

    private static RandomAccessFile nameless(File f) throws IOException {
        RandomAccessFile r = new RandomAccessFile(f, "rw");
        if (!f.delete()) {
            r.close();
            throw new IOException("cannot remove " + f);
        }
        return r;
    }

    void close() {
        for (RandomAccessFile f : new RandomAccessFile[] {treeFile, dataFile}) {
            try {
                f.close();
            } catch (IOException e) {
                // it has no name, so nothing stays
            }
        }
    }

    long scratchBytes() {
        return treeBytes + dataBytes;
    }

    // --- the first reading --------------------------------------------------------------------------------------------

    // All of the partition: its tree blocks kept, its trees found.
    void readTrees(DiskImage.Partition p, Watch w) throws IOException {
        InputStream in = p.in;
        long size = p.size;
        partition = size;
        // A tree block starts at a multiple of 4 KiB and may reach into the next part read.
        byte[] b = new byte[CHUNK_BYTES + NODE_MAX];
        int have = 0;
        int i = 0;
        long done = 0;
        long first = 0;
        while (true) {
            int n = (int) Math.min(CHUNK_BYTES, size - done);
            DiskImage.full(in, b, have, n);
            have += n;
            done += n;
            w.at(p.start + done, p.start + size);
            if (node == 0) {
                superblock(b, have);
                first = Le.i64(id, 0);
            }
            while (i + node <= have) {
                if (Le.i64(b, i + 32) == first && keepBlock(b, i, w)) {
                    i += node;
                } else {
                    i += 4096;
                }
            }
            if (done == size) {
                break;
            }
            // What is left is a possible block's start.
            int from = Math.min(i, have);
            System.arraycopy(b, from, b, 0, have - from);
            have -= from;
            i -= from;
        }
        trees();
    }

    private void superblock(byte[] b, int have) throws IOException {
        int s = 1 << 16;
        if (have < s + 4096 || !DiskImage.text(b, s + 64, 8).equals("_BHRfS_M")) {
            throw new ImportRefused("Expected a btrfs filesystem on " + DiskImage.PARTITION + "; found "
                    + (have > 1082 && Le.u16(b, 1080) == 0xef53 ? "ext4" : "something else"));
        }
        int sums = Le.u16(b, s + 196);
        if (sums != 0) {
            throw new ImportRefused("Expected a btrfs with CRC-32C checksums; found checksum type " + sums);
        }
        if (Le.i32(b, s) != Le.crc32c(b, s + 32, 4096 - 32)) {
            throw bad("superblock");
        }
        long features = Le.i64(b, s + 188);
        if ((features & ~FEATURES) != 0) {
            throw new ImportRefused("Expected a btrfs with features " + Long.toHexString(FEATURES) + "; found "
                    + Long.toHexString(features));
        }
        if (Le.i64(b, s + 136) != 1 || Le.i64(b, s + 96) != 0) {
            throw new ImportRefused("Expected a btrfs on one device, closed cleanly; found " + Le.i64(b, s + 136)
                    + " devices, log " + (Le.i64(b, s + 96) != 0 ? "in use" : "empty"));
        }
        sector = Le.i32(b, s + 144);
        node = Le.i32(b, s + 148);
        if (sector != 4096 || node < 4096 || node > NODE_MAX || Integer.bitCount(node) != 1) {
            throw new ImportRefused("Expected a btrfs with 4096-byte sectors and blocks up to 64 KiB; found " + sector
                    + " and " + node);
        }
        id = Arrays.copyOfRange(b, s + ((features & 0x400) != 0 ? 571 : 32), s + ((features & 0x400) != 0 ? 587 : 48));
        roots = new Tree(Le.i64(b, s + 80), Le.i64(b, s + 72), b[s + 198] & 0xff);
        chunkTree = new Tree(Le.i64(b, s + 88), Le.i64(b, s + 164), b[s + 199] & 0xff);
    }

    // The block at I kept if it is a sound tree block of this filesystem and newer than the one with its address.
    private boolean keepBlock(byte[] b, int i, Watch w) throws IOException {
        for (int k = 0; k < 16; k++) {
            if (b[i + 32 + k] != id[k]) {
                return false;
            }
        }
        if (Le.i32(b, i) != Le.crc32c(b, i + 32, node - 32)) {
            return false;
        }
        long at = Le.i64(b, i + 48);
        long generation = Le.i64(b, i + 80);
        long[] old = blocks.get(at);
        if (old != null && old[1] >= generation) {
            return true;
        }
        long to = old != null ? old[0] : treeBytes;
        if (old == null) {
            if (treeBytes + node > TREES_MAX) {
                throw new ImportRefused("The image's filesystem has more than " + SettingsStore.size(TREES_MAX)
                        + " of tree blocks");
            }
            w.room(node);
            treeBytes += node;
        }
        treeFile.seek(to);
        treeFile.write(b, i, node);
        blocks.put(at, new long[] {to, generation});
        return true;
    }

    // --- trees --------------------------------------------------------------------------------------------------------

    private byte[] block(long at, long generation, int level) throws IOException {
        long[] where = blocks.get(at);
        if (where == null || where[1] != generation) {
            throw bad("a tree block is missing");
        }
        byte[] b = cache.get(at);
        if (b == null) {
            b = new byte[node];
            treeFile.seek(where[0]);
            treeFile.readFully(b);
            cache.put(at, b);
        }
        int items = Le.i32(b, 96);
        if ((b[100] & 0xff) != level || items < 0 || items > (node - 101) / (level == 0 ? 25 : 33)) {
            throw bad("a tree block's header");
        }
        return b;
    }

    private static int compare(long o1, int t1, long f1, long o2, int t2, long f2) {
        int c = Long.compare(o1 + Long.MIN_VALUE, o2 + Long.MIN_VALUE);
        c = c != 0 ? c : Integer.compare(t1, t2);
        return c != 0 ? c : Long.compare(f1 + Long.MIN_VALUE, f2 + Long.MIN_VALUE);
    }

    // OBJECT's items of TYPE with an offset from LOW to HIGH, in order.
    private void scan(Tree t, long object, int type, long low, long high, Items to) throws IOException {
        if (t.level > 7) {
            throw bad("a tree's height");
        }
        scan(block(t.at, t.generation, t.level), t.level, object, type, low, high, to);
    }

    private void scan(byte[] b, int level, long object, int type, long low, long high, Items to) throws IOException {
        int n = Le.i32(b, 96);
        int step = level == 0 ? 25 : 33;
        for (int i = 0; i < n; i++) {
            int k = 101 + i * step;
            long o = Le.i64(b, k);
            int t = b[k + 8] & 0xff;
            long f = Le.i64(b, k + 9);
            if (i > 0 && compare(Le.i64(b, k - step), b[k - step + 8] & 0xff, Le.i64(b, k - step + 9), o, t, f) >= 0) {
                throw bad("keys out of order");
            }
            if (compare(o, t, f, object, type, high) > 0) {
                return;
            }
            if (level == 0) {
                if (compare(o, t, f, object, type, low) >= 0) {
                    long off = 101 + Le.u32(b, k + 17);
                    long len = Le.u32(b, k + 21);
                    if (off + len > node) {
                        throw bad("an item's place");
                    }
                    to.item(o, t, f, b, (int) off, (int) len);
                }
                continue;
            }
            // The last child that starts at or before LOW may hold it.
            int next = k + step;
            if (i + 1 < n && compare(Le.i64(b, next), b[next + 8] & 0xff, Le.i64(b, next + 9), object, type, low) <= 0) {
                continue;
            }
            byte[] c = block(Le.i64(b, k + 17), Le.i64(b, k + 25), level - 1);
            if (Le.i32(c, 96) < 1 || compare(Le.i64(c, 101), c[109] & 0xff, Le.i64(c, 110), o, t, f) != 0) {
                throw bad("a tree block under another key");
            }
            scan(c, level - 1, object, type, low, high, to);
        }
    }

    private static void least(int len, int least) throws IOException {
        if (len < least) {
            throw bad("a short item");
        }
    }

    private void trees() throws IOException {
        scan(chunkTree, 256, CHUNK_ITEM, 0, -1, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                least(len, 80);
                long size = Le.i64(b, off);
                long profile = Le.i64(b, off + 24) & 0x7f8;
                long at = Le.i64(b, off + 56);
                if (profile != 0 && profile != 0x20) {
                    throw new ImportRefused("Expected a btrfs without RAID; found profile " + Long.toHexString(profile));
                }
                if (offset < 0 || size <= 0 || at < 0 || size > partition || at > partition - size) {
                    throw bad("a chunk outside the partition");
                }
                chunks.put(offset, new long[] {size, at});
            }
        });
        sumTree = tree(7);
    }

    private Tree tree(long number) throws IOException {
        final Tree[] t = new Tree[1];
        scan(roots, number, ROOT_ITEM, 0, -1, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                least(len, 239);
                t[0] = new Tree(Le.i64(b, off + 176), Le.i64(b, off + 160), b[off + 238] & 0xff);
            }
        });
        if (t[0] == null) {
            throw bad("tree " + number + " is missing");
        }
        return t[0];
    }

    // --- files --------------------------------------------------------------------------------------------------------

    // The top directory of the subvolume that is mounted by default.
    Inode top() throws IOException {
        final long[] number = {5};
        scan(roots, 6, DIR_ITEM, 0, -1, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                least(len, 30);
                int n = Le.u16(b, off + 27);
                least(len, 30 + n);
                if (DiskImage.text(b, off + 30, n).equals("default")) {
                    number[0] = Le.i64(b, off);
                }
            }
        });
        return inode(tree(number[0]), 256);
    }

    private Inode inode(final Tree t, final long number) throws IOException {
        final Inode[] r = new Inode[1];
        scan(t, number, INODE_ITEM, 0, 0, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                least(len, 160);
                r[0] = new Inode(t, number, Le.i32(b, off + 52), Le.i64(b, off + 16),
                        (Le.i64(b, off + 64) & NODATASUM) == 0);
            }
        });
        if (r[0] == null || r[0].size < 0) {
            throw bad("a file's inode");
        }
        return r[0];
    }

    // The entries of directory D by name (one character for each byte).
    TreeMap<String, Inode> list(final Inode d) throws IOException {
        final TreeMap<String, long[]> found = new TreeMap<String, long[]>();
        scan(d.tree, d.number, DIR_INDEX, 0, -1, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                least(len, 30);
                int n = Le.u16(b, off + 27);
                least(len, 30 + n);
                String name = DiskImage.text(b, off + 30, n);
                if (name.length() != n || n == 0 || n > 255 || name.indexOf('/') >= 0 || name.equals(".")
                        || name.equals("..")) {
                    throw new ImportRefused("The image has a file named \"" + ImportRefused.shown(name) + "\"");
                }
                if (found.put(name, new long[] {Le.i64(b, off), b[off + 8] & 0xff}) != null) {
                    throw bad("two files of one name");
                }
            }
        });
        TreeMap<String, Inode> r = new TreeMap<String, Inode>();
        for (Map.Entry<String, long[]> e : found.entrySet()) {
            long[] to = e.getValue();
            r.put(e.getKey(), to[1] == ROOT_ITEM ? inode(tree(to[0]), 256) : inode(d.tree, to[0]));
        }
        return r;
    }

    private List<Extent> extents(final Inode f) throws IOException {
        if (f.extents != null) {
            return f.extents;
        }
        final List<Extent> l = new ArrayList<Extent>();
        scan(f.tree, f.number, EXTENT_DATA, 0, -1, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                least(len, 21);
                Extent e = new Extent();
                long ram = Le.i64(b, off + 8);
                int kind = b[off + 20];
                e.at = offset;
                e.packing = b[off + 16];
                if (e.packing < 0 || e.packing > 3 || b[off + 17] != 0 || Le.u16(b, off + 18) != 0) {
                    throw new ImportRefused("Expected files packed with zlib, LZO or zstd; found packing " + e.packing);
                }
                if (kind == 0) {
                    e.inline = Arrays.copyOfRange(b, off + 21, off + len);
                    e.size = ram;
                    e.unpacked = (int) ram;
                    if (offset != 0 || ram < 0 || ram > EXTENT_MAX || e.packing == 0 && ram != len - 21) {
                        throw bad("an extent in the tree");
                    }
                } else {
                    least(len, 53);
                    e.disk = kind == 2 ? 0 : Le.i64(b, off + 21);
                    e.packed = Le.i64(b, off + 29);
                    e.from = Le.i64(b, off + 37);
                    e.size = Le.i64(b, off + 45);
                    if (kind > 2 || kind < 0 || offset < 0 || e.size <= 0 || e.from < 0 || e.from > ram - e.size
                            || offset > Long.MAX_VALUE - e.size || e.disk < 0
                            || (offset | e.size | e.from | e.disk | e.packed) % sector != 0) {
                        throw bad("an extent's place");
                    }
                    if (e.packing != 0 && (ram > EXTENT_MAX || e.packed <= 0 || e.packed > EXTENT_MAX)) {
                        throw bad("an extent's size");
                    }
                    e.unpacked = e.packing == 0 ? 0 : (int) ram;
                }
                if (!l.isEmpty() && l.get(l.size() - 1).at + l.get(l.size() - 1).size > e.at) {
                    throw bad("extents overlap");
                }
                l.add(e);
            }
        });
        f.extents = l;
        return l;
    }

    // --- the data -----------------------------------------------------------------------------------------------------

    // Notes F's data for the next fetch.
    void want(Inode f) throws IOException {
        for (Extent e : extents(f)) {
            if (e.disk == 0) {
                continue;
            }
            long start = e.packing == 0 ? e.disk + e.from : e.disk;
            long size = e.packing == 0 ? e.size : e.packed;
            Map.Entry<Long, long[]> c = chunks.floorEntry(start);
            if (c == null || start < 0 || start - c.getKey() > c.getValue()[0] - size) {
                throw bad("data outside every chunk");
            }
            // Files may share data: the overlapping pieces become one.
            Piece p = new Piece();
            p.start = start;
            p.end = start + size;
            p.sums = f.sums;
            Map.Entry<Long, Piece> o = pieces.lowerEntry(p.end);
            if (o != null && o.getValue().start <= start && o.getValue().end >= p.end) {
                continue;
            }
            while (o != null && o.getValue().end > start) {
                p.start = Math.min(p.start, o.getValue().start);
                p.end = Math.max(p.end, o.getValue().end);
                p.sums |= o.getValue().sums;
                pieces.remove(o.getKey());
                o = pieces.lowerEntry(p.end);
            }
            p.physical = c.getValue()[1] + p.start - c.getKey();
            pieces.put(p.start, p);
        }
    }

    // How much the next fetch reads into the scratch file.
    long wanted() {
        long n = 0;
        for (Piece p : pieces.values()) {
            n += p.kept < 0 ? p.end - p.start : 0;
        }
        return n;
    }

    // The pieces the next fetch reads, by their place in the partition.
    private TreeMap<Long, Piece> todo() throws IOException {
        TreeMap<Long, Piece> todo = new TreeMap<Long, Piece>();
        for (Piece p : pieces.values()) {
            if (p.kept < 0) {
                // Two chunks on the same place: only a damaged map has them.
                Map.Entry<Long, Piece> o = todo.floorEntry(p.physical + p.end - p.start - 1);
                if (o != null && o.getKey() + o.getValue().end - o.getValue().start > p.physical) {
                    throw bad("chunks overlap");
                }
                todo.put(p.physical, p);
            }
        }
        return todo;
    }

    // Where in the partition the next fetch reads: {from, to}, rising.
    long[][] missing() throws IOException {
        List<long[]> r = new ArrayList<long[]>();
        for (Piece p : todo().values()) {
            r.add(new long[] {p.physical, p.physical + p.end - p.start});
        }
        return r.toArray(new long[0][]);
    }

    // The partition again, opened for missing(): the noted data kept, each sector against its checksum.
    void fetch(DiskImage.Partition from, Watch w) throws IOException {
        InputStream in = from.in;
        TreeMap<Long, Piece> todo = todo();
        long all = wanted();
        long got = 0;
        long last = todo.isEmpty() ? 0 : todo.lastKey() + todo.lastEntry().getValue().end
                - todo.lastEntry().getValue().start;
        w.room(all);
        byte[] b = new byte[CHUNK_BYTES];
        long at = 0;
        for (Piece p : todo.values()) {
            int[] sums = p.sums ? sums(p) : null;
            dataFile.seek(dataBytes);
            int s = 0;
            long next = p.physical;
            while (next < p.physical + p.end - p.start) {
                // Up to the piece, then the piece.
                boolean keep = at == next;
                if (!keep && from.jumps) {
                    in.skip(next - at);
                    at = next;
                    continue;
                }
                int n = (int) Math.min(b.length, keep ? p.physical + p.end - p.start - at : next - at);
                DiskImage.full(in, b, 0, n);
                at += n;
                got += keep ? n : 0;
                // Where the rest costs nothing, the wanted data is the measure.
                w.at(from.jumps ? got : from.start + at, from.jumps ? all : from.start + last);
                if (!keep) {
                    continue;
                }
                for (int i = 0; sums != null && i < n; i += sector) {
                    if (Le.crc32c(b, i, sector) != sums[s++]) {
                        throw bad("data does not match its checksum: download the file again");
                    }
                }
                dataFile.write(b, 0, n);
                next = at;
            }
            p.kept = dataBytes;
            dataBytes += p.end - p.start;
        }
    }

    private int[] sums(final Piece p) throws IOException {
        int n = (int) ((p.end - p.start) / sector);
        final int[] sums = new int[n];
        final boolean[] have = new boolean[n];
        // An item covers as many sectors as its checksums (at most a block of them).
        long before = (long) node / 4 * sector;
        scan(sumTree, -10, EXTENT_CSUM, Math.max(p.start - before, 0), p.end - 1, new Items() {
            @Override
            public void item(long object, int type, long offset, byte[] b, int off, int len) throws IOException {
                for (int i = 0; i < len / 4; i++) {
                    long k = (offset - p.start) / sector + i;
                    if (k >= 0 && k < sums.length) {
                        sums[(int) k] = Le.i32(b, off + 4 * i);
                        have[(int) k] = true;
                    }
                }
            }
        });
        for (boolean h : have) {
            if (!h) {
                throw bad("data without a checksum");
            }
        }
        return sums;
    }

    // Whether F's data has been fetched.
    boolean here(Inode f) throws IOException {
        for (Extent e : extents(f)) {
            if (e.disk != 0 && keptAt(e, false) < 0) {
                return false;
            }
        }
        return true;
    }

    private long keptAt(Extent e, boolean must) throws IOException {
        long start = e.packing == 0 ? e.disk + e.from : e.disk;
        Map.Entry<Long, Piece> p = pieces.floorEntry(start);
        if (p == null || p.getValue().kept < 0
                || p.getValue().end < start + (e.packing == 0 ? e.size : e.packed)) {
            if (must) {
                throw new IllegalStateException("data that was not fetched");
            }
            return -1;
        }
        return p.getValue().kept + start - p.getKey();
    }

    // Up to LEN bytes of F at POS into B from OFF; returns how many (fewer only at the file's end).
    int read(Inode f, long pos, byte[] b, int off, int len) throws IOException {
        int n = (int) Math.max(0, Math.min(len, f.size - pos));
        Arrays.fill(b, off, off + n, (byte) 0);         // what no extent covers is zeros
        List<Extent> l = extents(f);
        // The first extent that ends after POS
        int low = 0;
        int high = l.size();
        while (low < high) {
            int m = (low + high) >>> 1;
            if (l.get(m).at + l.get(m).size <= pos) {
                low = m + 1;
            } else {
                high = m;
            }
        }
        for (int i = low; i < l.size() && l.get(i).at < pos + n; i++) {
            Extent e = l.get(i);
            long from = Math.max(e.at, pos);
            int k = (int) (Math.min(e.at + e.size, pos + n) - from);
            int to = off + (int) (from - pos);
            if (e.inline != null && e.packing == 0) {
                System.arraycopy(e.inline, (int) (from - e.at), b, to, k);
            } else if (e.inline == null && e.disk == 0) {
                continue;
            } else if (e.packing == 0) {
                dataFile.seek(keptAt(e, true) + from - e.at);
                dataFile.readFully(b, to, k);
            } else {
                unpack(e);
                System.arraycopy(unpacked, (int) (e.from + from - e.at), b, to, k);
            }
        }
        return n;
    }

    // The whole of a compressed extent into UNPACKED.
    private void unpack(Extent e) throws IOException {
        if (unpackedOf == e) {
            return;
        }
        unpackedOf = null;
        byte[] in = e.inline;
        if (in == null) {
            in = new byte[(int) e.packed];
            dataFile.seek(keptAt(e, true));
            dataFile.readFully(in);
        }
        int n = e.packing == 1 ? zlib(in) : e.packing == 2 ? lzo(in) : zstd.decompress(in, 0, in.length, unpacked);
        // The last sector of a file may be packed without the zeros after the file's end.
        if (n <= e.unpacked - sector) {
            throw bad("an extent of " + e.unpacked + " bytes holds only " + n);
        }
        if (n < e.unpacked) {
            Arrays.fill(unpacked, n, e.unpacked, (byte) 0);
        }
        unpackedOf = e;
    }

    private int zlib(byte[] in) throws IOException {
        Inflater z = new Inflater();
        try {
            z.setInput(in);
            int n = 0;
            while (n < unpacked.length && !z.finished()) {
                int k = z.inflate(unpacked, n, unpacked.length - n);
                if (k == 0 && (z.needsInput() || z.needsDictionary())) {
                    break;
                }
                n += k;
            }
            return n;
        } catch (DataFormatException x) {
            throw bad("zlib data");
        } finally {
            z.end();
        }
    }

    // btrfs's LZO: the total length, then one length and block for each sector; a length never crosses a sector.
    private int lzo(byte[] in) throws IOException {
        long total = in.length < 4 ? -1 : Le.u32(in, 0);
        if (total < 4 || total > in.length) {
            throw bad("LZO data");
        }
        int p = 4;
        int n = 0;
        while (p < total && n < unpacked.length) {
            int left = sector - p % sector;
            if (left < 4) {
                p += left;
                if (p >= total) {
                    break;
                }
            }
            if (p + 4 > total) {
                throw bad("LZO data");
            }
            long len = Le.u32(in, p);
            p += 4;
            if (len > total - p) {
                throw bad("LZO data");
            }
            n += Lzo.decompress(in, p, (int) len, unpacked, n, Math.min(sector, unpacked.length - n));
            p += (int) len;
        }
        return n;
    }

    // A symlink's target.
    String link(Inode f) throws IOException {
        byte[] b = new byte[4096];
        if (f.size < 1 || f.size >= b.length || !here(f)) {
            throw bad("a symlink");
        }
        int n = read(f, 0, b, 0, b.length);
        String s = DiskImage.text(b, 0, n);
        if (s.length() != n) {
            throw bad("a symlink");
        }
        return s;
    }
}
