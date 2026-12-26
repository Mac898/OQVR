// SPDX-License-Identifier: GPL-3.0-or-later
//
// Writes one squashfs 4.0 image: gzip, 128 KiB blocks, every file root's, every time 0, no extended attributes, no
// fragments (a file's last block is a short one). The same files give the same bytes for the same zlib. The format is
// the kernel's squashfs_fs.h. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.Deflater;

final class Squashfs {
    static final long MAX = 2L << 30;           // the loader's limit for the add-on image
    private static final int BLOCK = 1 << 17;
    private static final int META = 8192;
    private static final int PLAIN = 1 << 24;   // a data block that is stored as it is
    private static final Charset LATIN1 = Charset.forName("ISO-8859-1");

    // A file's content.
    interface Content {
        // The bytes at POS into B, B's length of them unless the file ends first; returns how many.
        int read(long pos, byte[] b) throws IOException;
    }

    private static final class Node {
        final int mode;
        TreeMap<String, Node> children;         // a directory's
        String target;                          // a symlink's
        long size;
        long start;
        int[] blocks;                           // a file's
        int number;
        int type;
        long ref;                               // the inode's place: its metadata block's start << 16 | offset in it

        Node(int mode) {
            this.mode = mode;
        }
    }

    // Metadata: 8 KiB blocks, each compressed and with its length in front.
    private final class Meta {
        final ByteArrayOutputStream done = new ByteArrayOutputStream();
        final ByteArrayOutputStream cur = new ByteArrayOutputStream();

        long place() {
            return (long) done.size() << 16 | cur.size();
        }

        void put(byte[] b, int len) {
            int o = 0;
            while (o < len) {
                int n = Math.min(len - o, META - cur.size());
                cur.write(b, o, n);
                o += n;
                if (cur.size() == META) {
                    flush();
                }
            }
        }

        void flush() {
            if (cur.size() > 0) {
                byte[] b = cur.toByteArray();
                cur.reset();
                int n = pack(b, b.length);
                int head = n < b.length ? n : b.length | 0x8000;
                done.write(head);
                done.write(head >> 8);
                done.write(n < b.length ? packed : b, 0, Math.min(n, b.length));
            }
        }
    }

    private final File file;
    private final OutputStream out;
    private long at;
    private final Node root = new Node(0755);
    private final List<Node> all = new ArrayList<Node>();
    private final Deflater zip = new Deflater(Deflater.BEST_COMPRESSION);
    private final byte[] packed = new byte[BLOCK];
    private final Meta inodes = new Meta();
    private final Meta listings = new Meta();

    Squashfs(File f) throws IOException {
        file = f;
        out = new BufferedOutputStream(new FileOutputStream(f), 1 << 20);
        write(new byte[96], 96);                // the superblock's place
    }

    // N bytes of B into PACKED; returns the size, or N when that is not smaller.
    private int pack(byte[] b, int n) {
        zip.reset();
        zip.setInput(b, 0, n);
        zip.finish();
        int k = zip.deflate(packed, 0, Math.min(packed.length, n));
        return zip.finished() && k < n ? k : n;
    }

    private void write(byte[] b, int n) throws IOException {
        if (at + n > MAX) {
            throw new ImportRefused("The image's SteamVR does not fit the add-on image's " + SettingsStore.size(MAX));
        }
        out.write(b, 0, n);
        at += n;
    }

    // PATH's node, its directories made; a path is added once.
    private void put(String path, Node n) {
        Node d = root;
        String[] parts = path.split("/");
        for (int i = 0; ; i++) {
            if (d.children == null) {
                d.children = new TreeMap<String, Node>();
            }
            if (i == parts.length - 1) {
                d.children.put(parts[i], n);
                return;
            }
            Node c = d.children.get(parts[i]);
            if (c == null) {
                c = new Node(0755);
                d.children.put(parts[i], c);
            }
            d = c;
        }
    }

    void file(String path, int mode, long size, Content content) throws IOException {
        Node n = new Node(mode & 0777);
        n.size = size;
        n.start = at;
        n.blocks = new int[(int) ((size + BLOCK - 1) / BLOCK)];
        byte[] b = new byte[BLOCK];
        for (int i = 0; i < n.blocks.length; i++) {
            int len = (int) Math.min(BLOCK, size - (long) i * BLOCK);
            if (content.read((long) i * BLOCK, b) != len) {
                throw new IOException("a file of the image ends early");
            }
            int k = pack(b, len);
            n.blocks[i] = k < len ? k : len | PLAIN;
            write(k < len ? packed : b, k);
        }
        put(path, n);
    }

    void link(String path, String target) {
        Node n = new Node(0777);
        n.target = target;
        put(path, n);
    }

    // The tables and the superblock; the file is complete and on the storage when this returns. Returns its size.
    long finish() throws IOException {
        number(root);
        inode(root, all.size() + 1);
        inodes.flush();
        listings.flush();
        long inodeTable = at;
        write(inodes.done.toByteArray(), inodes.done.size());
        long listingTable = at;
        write(listings.done.toByteArray(), listings.done.size());
        ByteBuffer refs = Le.buffer(8 * all.size());
        for (Node n : all) {
            refs.putLong(n.ref);
        }
        long export = table(refs.array());
        long ids = table(new byte[4]);          // one id: 0, root
        long size = at;
        write(new byte[(int) (-at & 4095)], (int) (-at & 4095));
        out.close();
        ByteBuffer s = Le.buffer(96);
        s.putInt(0x73717368).putInt(all.size()).putInt(0).putInt(BLOCK).putInt(0);
        s.putShort((short) 1).putShort((short) 17);
        s.putShort((short) (0x10 | 0x80 | 0x200));      // no fragments, exportable, no extended attributes
        s.putShort((short) 1).putShort((short) 4).putShort((short) 0);
        s.putLong(root.ref).putLong(size).putLong(ids).putLong(-1).putLong(inodeTable).putLong(listingTable);
        s.putLong(-1).putLong(export);
        RandomAccessFile f = new RandomAccessFile(file, "rw");
        try {
            f.write(s.array());
            f.getFD().sync();
        } finally {
            f.close();
        }
        zip.end();
        return at;
    }

    void close() {
        try {
            out.close();
        } catch (IOException e) {
            // the caller removes the file
        }
        zip.end();
    }

    // A table of metadata blocks and, after them, the list of their places, which is what the superblock points to.
    private long table(byte[] b) throws IOException {
        int n = (b.length + META - 1) / META;
        ByteBuffer index = Le.buffer(8 * n);
        for (int i = 0; i < n; i++) {
            index.putLong(at);
            Meta m = new Meta();
            byte[] part = java.util.Arrays.copyOfRange(b, i * META, Math.min(b.length, (i + 1) * META));
            m.put(part, part.length);
            m.flush();
            write(m.done.toByteArray(), m.done.size());
        }
        long start = at;
        write(index.array(), index.capacity());
        return start;
    }

    private void number(Node n) {
        all.add(n);
        n.number = all.size();
        if (n.children != null) {
            for (Node c : n.children.values()) {
                number(c);
            }
        }
    }

    // N's inode, after its children's: a directory's listing needs their places.
    private void inode(Node n, int parent) {
        if (n.target != null) {
            byte[] t = n.target.getBytes(LATIN1);
            ByteBuffer b = head(n, 3, 8 + t.length);
            put(n, b.putInt(1).putInt(t.length).put(t));
            return;
        }
        if (n.blocks != null) {
            ByteBuffer b = head(n, 2, 16 + 4 * n.blocks.length);
            b.putInt((int) n.start).putInt(-1).putInt(0).putInt((int) n.size);
            for (int s : n.blocks) {
                b.putInt(s);
            }
            put(n, b);
            return;
        }
        TreeMap<String, Node> children = n.children != null ? n.children : new TreeMap<String, Node>();
        int subdirs = 0;
        for (Node c : children.values()) {
            inode(c, n.number);
            subdirs += c.target == null && c.blocks == null ? 1 : 0;
        }
        long place = listings.place();
        int size = listing(new ArrayList<Map.Entry<String, Node>>(children.entrySet())) + 3;
        if (size < 1 << 16) {
            put(n, head(n, 1, 16).putInt((int) (place >> 16)).putInt(2 + subdirs).putShort((short) size)
                    .putShort((short) place).putInt(parent));
        } else {
            ByteBuffer b = head(n, 8, 24).putInt(2 + subdirs).putInt(size).putInt((int) (place >> 16)).putInt(parent);
            put(n, b.putShort((short) 0).putShort((short) place).putInt(-1));
        }
    }

    private static ByteBuffer head(Node n, int type, int more) {
        n.type = type == 8 ? 1 : type;
        return Le.buffer(16 + more).putShort((short) type).putShort((short) n.mode).putShort((short) 0)
                .putShort((short) 0).putInt(0).putInt(n.number);
    }

    private void put(Node n, ByteBuffer b) {
        n.ref = inodes.place();
        inodes.put(b.array(), b.capacity());
    }

    // One directory's entries in runs that share an inode block; returns the bytes before compression.
    private int listing(List<Map.Entry<String, Node>> l) {
        int bytes = 0;
        int i = 0;
        while (i < l.size()) {
            Node first = l.get(i).getValue();
            int n = 1;
            while (i + n < l.size() && n < 256) {
                Node c = l.get(i + n).getValue();
                if (c.ref >> 16 != first.ref >> 16 || Math.abs(c.number - first.number) > 32767) {
                    break;
                }
                n++;
            }
            listings.put(Le.buffer(12).putInt(n - 1).putInt((int) (first.ref >> 16)).putInt(first.number).array(), 12);
            bytes += 12;
            for (int end = i + n; i < end; i++) {
                Node c = l.get(i).getValue();
                byte[] name = l.get(i).getKey().getBytes(LATIN1);
                listings.put(Le.buffer(8 + name.length).putShort((short) c.ref).putShort((short) (c.number - first.number))
                        .putShort((short) c.type).putShort((short) (name.length - 1)).put(name).array(), 8 + name.length);
                bytes += 8 + name.length;
            }
        }
        return bytes;
    }
}
