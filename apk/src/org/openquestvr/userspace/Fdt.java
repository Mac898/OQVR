// SPDX-License-Identifier: GPL-3.0-or-later
//
// A flattened device tree (DTB), read and written back: just enough to add the one node the launch needs, the
// reservation of the secure ION ranges Android holds at this moment (/reserved-memory/qkx-ionsec, no-map). The
// result is byte for byte what `fdtput -c` and two `fdtput` property writes make of the same input (the node becomes
// the first child, its properties are no-map then reg, a new property name is appended to the strings block, the
// blob is written packed), so it can be checked against fdtput on a PC.
//
// The ranges arrive as the kernel module prints them (`0x<start>-0x<end>`, end inclusive) and are merged into
// 2 MiB-aligned blocks, because early memblock cannot grow its region array and every no-map range costs a split.
package org.openquestvr.userspace;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class Fdt {
    static final int MAGIC = 0xd00dfeed;
    static final int BEGIN_NODE = 1, END_NODE = 2, PROP = 3, NOP = 4, END = 9;
    static final long BLOCK = 2L << 20;
    static final Charset ASCII = Charset.forName("US-ASCII");

    // pad: the bytes after the value (or the name's NUL) up to the 4-byte boundary as the input had them; a writer
    // (libfdt too) keeps them, so an unchanged property is written back byte for byte. New ones get zeros.
    static final class Prop {
        final String name;
        final byte[] value;
        final byte[] pad;

        Prop(String name, byte[] value) {
            this(name, value, new byte[((value.length + 3) & ~3) - value.length]);
        }

        Prop(String name, byte[] value, byte[] pad) {
            this.name = name;
            this.value = value;
            this.pad = pad;
        }
    }

    static final class Node {
        final String name;
        final byte[] pad;
        final List<Prop> props = new ArrayList<Prop>();
        final List<Node> kids = new ArrayList<Node>();

        Node(String name) {
            this(name, new byte[((name.length() + 4) & ~3) - name.length()]);
        }

        Node(String name, byte[] pad) {
            this.name = name;
            this.pad = pad;
        }

        Node kid(String n) {
            for (Node k : kids) {
                if (k.name.equals(n)) {
                    return k;
                }
            }
            return null;
        }

        Prop prop(String n) {
            for (Prop p : props) {
                if (p.name.equals(n)) {
                    return p;
                }
            }
            return null;
        }
    }

    private final int bootCpu;
    private final int lastComp;
    private final byte[] rsvmap;           // the memory reservation block, terminator included
    private byte[] strings;
    final Node root;

    private Fdt(int bootCpu, int lastComp, byte[] rsvmap, byte[] strings, Node root) {
        this.bootCpu = bootCpu;
        this.lastComp = lastComp;
        this.rsvmap = rsvmap;
        this.strings = strings;
        this.root = root;
    }

    static Fdt parse(byte[] b) throws IOException {
        ByteBuffer bb = ByteBuffer.wrap(b);
        if (b.length < 40 || bb.getInt(0) != MAGIC) {
            throw new IOException("not a device tree");
        }
        int total = bb.getInt(4), offStruct = bb.getInt(8), offStrings = bb.getInt(12), offRsv = bb.getInt(16);
        int version = bb.getInt(20), lastComp = bb.getInt(24), bootCpu = bb.getInt(28);
        int sizeStrings = bb.getInt(32), sizeStruct = bb.getInt(36);
        if (total != b.length || version < 17 || lastComp > 17) {
            throw new IOException("unsupported device tree (size " + total + ", version " + version + ")");
        }
        if (offRsv < 40 || offRsv % 8 != 0 || offStruct < offRsv || offStruct + (long) sizeStruct > total
                || offStrings + (long) sizeStrings > total) {
            throw new IOException("device tree blocks out of bounds");
        }
        int r = offRsv;
        while (true) {
            if (r + 16 > offStruct) {
                throw new IOException("unterminated memory reservation block");
            }
            long a = bb.getLong(r), s = bb.getLong(r + 8);
            r += 16;
            if (a == 0 && s == 0) {
                break;
            }
        }
        byte[] rsv = Arrays.copyOfRange(b, offRsv, r);
        byte[] str = Arrays.copyOfRange(b, offStrings, offStrings + sizeStrings);

        int p = offStruct, end = offStruct + sizeStruct;
        List<Node> stack = new ArrayList<Node>();
        Node root = null;
        boolean done = false;
        while (!done) {
            if (p + 4 > end) {
                throw new IOException("structure block ends early");
            }
            int tok = bb.getInt(p);
            p += 4;
            switch (tok) {
            case BEGIN_NODE: {
                int z = p;
                while (z < end && b[z] != 0) {
                    z++;
                }
                if (z >= end) {
                    throw new IOException("bad node name");
                }
                Node n = new Node(new String(b, p, z - p, ASCII), Arrays.copyOfRange(b, z, align4(z + 1)));
                p = align4(z + 1);
                if (stack.isEmpty()) {
                    if (root != null) {
                        throw new IOException("two root nodes");
                    }
                    root = n;
                } else {
                    stack.get(stack.size() - 1).kids.add(n);
                }
                stack.add(n);
                break;
            }
            case END_NODE:
                if (stack.isEmpty()) {
                    throw new IOException("unbalanced node end");
                }
                stack.remove(stack.size() - 1);
                break;
            case PROP: {
                if (stack.isEmpty() || p + 8 > end) {
                    throw new IOException("property outside a node");
                }
                int len = bb.getInt(p), nameOff = bb.getInt(p + 4);
                p += 8;
                if (len < 0 || p + len > end || nameOff < 0 || nameOff >= str.length) {
                    throw new IOException("bad property");
                }
                if (align4(p + len) > end) {
                    throw new IOException("bad property");
                }
                stack.get(stack.size() - 1).props.add(new Prop(cstr(str, nameOff), Arrays.copyOfRange(b, p, p + len),
                        Arrays.copyOfRange(b, p + len, align4(p + len))));
                p = align4(p + len);
                break;
            }
            case NOP:
                break;
            case END:
                done = true;
                break;
            default:
                throw new IOException("bad token " + tok);
            }
        }
        if (root == null || !stack.isEmpty()) {
            throw new IOException("unbalanced structure block");
        }
        return new Fdt(bootCpu, lastComp, rsv, str, root);
    }

    private static int align4(int x) {
        return (x + 3) & ~3;
    }

    private static String cstr(byte[] s, int off) throws IOException {
        int z = off;
        while (z < s.length && s[z] != 0) {
            z++;
        }
        if (z >= s.length) {
            throw new IOException("unterminated string");
        }
        return new String(s, off, z - off, ASCII);
    }

    // As libfdt finds a name: anywhere in the strings block, followed by its NUL (a suffix of a longer name counts);
    // appended when absent.
    private int stringOffset(String name) {
        byte[] n = (name + "\0").getBytes(ASCII);
        for (int i = 0; i + n.length <= strings.length; i++) {
            boolean ok = true;
            for (int j = 0; j < n.length && ok; j++) {
                ok = strings[i + j] == n[j];
            }
            if (ok) {
                return i;
            }
        }
        int off = strings.length;
        byte[] s = Arrays.copyOf(strings, strings.length + n.length);
        System.arraycopy(n, 0, s, off, n.length);
        strings = s;
        return off;
    }

    Node node(String path) {
        Node n = root;
        for (String part : path.split("/")) {
            if (part.isEmpty()) {
                continue;
            }
            n = n.kid(part);
            if (n == null) {
                return null;
            }
        }
        return n;
    }

    byte[] toBytes() {
        ByteArrayOutputStream st = new ByteArrayOutputStream();
        writeNode(st, root);
        putInt(st, END);
        byte[] struct = st.toByteArray();
        int offRsv = 40;
        int offStruct = offRsv + rsvmap.length;
        int offStrings = offStruct + struct.length;
        int total = offStrings + strings.length;
        ByteBuffer out = ByteBuffer.allocate(total);
        out.putInt(MAGIC).putInt(total).putInt(offStruct).putInt(offStrings).putInt(offRsv).putInt(17)
                .putInt(lastComp).putInt(bootCpu).putInt(strings.length).putInt(struct.length);
        out.put(rsvmap).put(struct).put(strings);
        return out.array();
    }

    private void writeNode(ByteArrayOutputStream st, Node n) {
        putInt(st, BEGIN_NODE);
        byte[] name = n.name.getBytes(ASCII);
        st.write(name, 0, name.length);
        st.write(n.pad, 0, n.pad.length);
        for (Prop p : n.props) {
            putInt(st, PROP);
            putInt(st, p.value.length);
            putInt(st, stringOffset(p.name));
            st.write(p.value, 0, p.value.length);
            st.write(p.pad, 0, p.pad.length);
        }
        for (Node k : n.kids) {
            writeNode(st, k);
        }
        putInt(st, END_NODE);
    }

    private static void putInt(ByteArrayOutputStream st, int v) {
        st.write(v >>> 24);
        st.write(v >>> 16);
        st.write(v >>> 8);
        st.write(v);
    }

    static long cellsToLong(byte[] v) {
        long x = 0;
        for (byte c : v) {
            x = (x << 8) | (c & 0xff);
        }
        return x;
    }

    // --- the secure ION ranges -------------------------------------------------------------------------------------

    private static final Pattern RANGE = Pattern.compile("0x([0-9a-f]{1,16})-0x([0-9a-f]{1,16})");

    // The ranges sorted, each widened to 2 MiB boundaries (the start down, the inclusive end up as the module prints
    // it), overlapping or touching ones merged: {start, end} pairs, end exclusive.
    static List<long[]> mergeRanges(List<String> lines) throws IOException {
        List<long[]> in = new ArrayList<long[]>();
        for (String l : lines) {
            Matcher m = RANGE.matcher(l);
            if (!m.find()) {
                throw new IOException("not a range: " + l);
            }
            long a, b;
            try {
                a = Long.parseLong(m.group(1), 16);
                b = Long.parseLong(m.group(2), 16);
            } catch (NumberFormatException e) {
                throw new IOException("bad range: " + l);
            }
            if (b < a || b > (1L << 40)) {
                throw new IOException("bad range: " + l);
            }
            in.add(new long[] {a, b});
        }
        Collections.sort(in, new Comparator<long[]>() {
            @Override
            public int compare(long[] x, long[] y) {
                return x[0] != y[0] ? Long.compare(x[0], y[0]) : Long.compare(x[1], y[1]);
            }
        });
        List<long[]> out = new ArrayList<long[]>();
        for (long[] r : in) {
            long a = r[0] & ~(BLOCK - 1), b = (r[1] + BLOCK - 1) & ~(BLOCK - 1);
            if (!out.isEmpty() && a <= out.get(out.size() - 1)[1]) {
                long[] last = out.get(out.size() - 1);
                last[1] = Math.max(last[1], b);
            } else {
                out.add(new long[] {a, b});
            }
        }
        return out;
    }

    // /reserved-memory/qkx-ionsec with the merged blocks (2 address and 2 size cells). Refuses if the node exists
    // already, if there is no range, or if the parent is not laid out as the launch expects.
    void addIonsec(List<long[]> blocks) throws IOException {
        Node rm = node("/reserved-memory");
        if (rm == null) {
            throw new IOException("no /reserved-memory");
        }
        Prop ac = rm.prop("#address-cells"), sc = rm.prop("#size-cells");
        if (ac == null || sc == null || cellsToLong(ac.value) != 2 || cellsToLong(sc.value) != 2) {
            throw new IOException("/reserved-memory does not use 2 address and 2 size cells");
        }
        if (rm.kid("qkx-ionsec") != null) {
            throw new IOException("/reserved-memory/qkx-ionsec exists already");
        }
        if (blocks.isEmpty()) {
            throw new IOException("no secure ranges");
        }
        ByteBuffer reg = ByteBuffer.allocate(16 * blocks.size());
        for (long[] b : blocks) {
            reg.putLong(b[0]).putLong(b[1] - b[0]);
        }
        Node n = new Node("qkx-ionsec");
        n.props.add(new Prop("no-map", new byte[] {0}));
        n.props.add(new Prop("reg", reg.array()));
        rm.kids.add(0, n);
    }

    // The checks the launch relies on: the handoff's two no-map reservations at their fixed places, and /chosen's
    // initrd range of exactly initrdLength bytes.
    void checkLaunchNodes(long initrdLength) throws IOException {
        Node rm = node("/reserved-memory");
        checkReservation(rm, "qkx-keys@933ff000", 0x933ff000L, 0x1000L);
        checkReservation(rm, "qkx-meta@92f00000", 0x92f00000L, 0x100000L);
        Node ch = node("/chosen");
        Prop s = ch == null ? null : ch.prop("linux,initrd-start");
        Prop e = ch == null ? null : ch.prop("linux,initrd-end");
        if (s == null || e == null || cellsToLong(e.value) - cellsToLong(s.value) != initrdLength) {
            throw new IOException("/chosen's initrd range is not " + initrdLength + " bytes");
        }
    }

    private static void checkReservation(Node rm, String name, long base, long size) throws IOException {
        Node n = rm == null ? null : rm.kid(name);
        Prop reg = n == null ? null : n.prop("reg");
        if (reg == null || reg.value.length != 16 || n.prop("no-map") == null) {
            throw new IOException("/reserved-memory/" + name + " missing or not no-map");
        }
        ByteBuffer v = ByteBuffer.wrap(reg.value);
        if (v.getLong(0) != base || v.getLong(8) != size) {
            throw new IOException("/reserved-memory/" + name + " at another place");
        }
    }
}
