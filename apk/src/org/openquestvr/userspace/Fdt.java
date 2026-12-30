// SPDX-License-Identifier: GPL-3.0-or-later
//
// A flattened device tree (DTB), read and written back: just enough to add the one node the launch needs, the
// reservation of the secure ION ranges Android holds at this moment (/reserved-memory/qkx-ionsec, no-map), one
// property, the battery pack's age state (setPackAge), and to set another, the display panel's compatible (setPanel).
// For a storage chip that needs it, also the power cycle at its start (setStoragePowerCycle).
// The result is byte for byte what `fdtput -c` and `fdtput` property writes make of the same input (the node becomes the
// first child, its properties are no-map then reg, a new property comes first in its node, its name is appended to the
// strings block, the blob is written packed), but for the padding after a changed value (zeros here), so it can be
// checked against fdtput on a PC.
//
// The ranges arrive as the kernel module prints them (`0x<start>-0x<end>`, end exclusive) and are merged into
// 2 MiB-aligned blocks, because early memblock cannot grow its region array and every no-map range costs a split;
// then the closest neighbours are joined until at most MAX_BLOCKS remain (joinBlocks).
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

    // The ranges sorted, each widened to 2 MiB boundaries (the start down, the exclusive end up),
    // overlapping or touching ones merged: {start, end} pairs, end exclusive.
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

    // At most this many secure-range blocks: the next kernel's early memblock array (128 regions, no resize before
    // paging) must still hold the DT's own no-map nodes and the splits every block costs.
    static final int MAX_BLOCKS = 40;
    // The loader's window (kernel, initrd, device tree): the next kernel has it reserved before it marks these blocks.
    static final long WINDOW_LO = 0x90000000L, WINDOW_HI = 0x93400000L;

    // Android's secure ranges leave no room for Linux: a state of this Android, not a fault of the app's files.
    static final class NoRoomException extends IOException {
        private static final long serialVersionUID = 1;

        NoRoomException(String why) {
            super(why);
        }
    }

    static final class Joined {
        final List<long[]> blocks;
        final int before;
        final long addedMiB;

        Joined(List<long[]> blocks, int before, long addedMiB) {
            this.blocks = blocks;
            this.before = before;
            this.addedMiB = addedMiB;
        }

        String line() {
            return "merged " + before + " blocks to " + blocks.size() + " (+" + addedMiB + " MiB no-map)";
        }
    }

    // A child as libfdt finds it by name: the exact name, or, for a name without a unit address, the first child
    // whose name is that name followed by '@'.
    private static Node kidLike(Node n, String name) {
        if (n == null) {
            return null;
        }
        for (Node k : n.kids) {
            if (k.name.equals(name) || (name.indexOf('@') < 0 && k.name.startsWith(name + "@"))) {
                return k;
            }
        }
        return null;
    }

    // The device tree's fixed reserved-memory regions for launch.sh's comparison with the running Android's: a header
    // line, then `r BASE SIZE NAME` (hex, no prefix), and ` no-map` if Linux never maps it, for each /reserved-memory
    // child with a reg, unless its status says disabled. The cells must be 2 and 2 (as the launch nodes are checked).
    String reservedList() throws IOException {
        Node rm = node("/reserved-memory");
        if (rm == null) {
            throw new IOException("no /reserved-memory");
        }
        StringBuilder s = new StringBuilder("oqvr-reserved 1\n");
        for (Node k : rm.kids) {
            Prop st = k.prop("status");
            if (st != null) {
                String v = new String(st.value, ASCII).replace("\0", "");
                if (!v.equals("okay") && !v.equals("ok")) {
                    continue;
                }
            }
            if (!k.name.matches("[A-Za-z0-9,._+@-]{1,64}")) {
                throw new IOException("unexpected reserved-memory node name");
            }
            for (long[] r : regPairs(k)) {
                s.append("r ").append(Long.toHexString(r[0])).append(' ').append(Long.toHexString(r[1] - r[0]))
                        .append(' ').append(k.name).append(k.prop("no-map") != null ? " no-map\n" : "\n");
            }
        }
        return s.toString();
    }

    // A reg property read as (2 address, 2 size) cell tuples: {start, end} pairs, end exclusive; empty if absent.
    private static List<long[]> regPairs(Node n) {
        List<long[]> out = new ArrayList<long[]>();
        Prop p = n == null ? null : n.prop("reg");
        if (p == null) {
            return out;
        }
        ByteBuffer v = ByteBuffer.wrap(p.value);
        for (int i = 0; i + 16 <= p.value.length; i += 16) {
            long a = v.getLong(i);
            out.add(new long[] {a, a + v.getLong(i + 8)});
        }
        return out;
    }

    private static boolean hit(long a, long b, List<long[]> rs) {
        for (long[] r : rs) {
            if (a < r[1] && r[0] < b) {
                return true;
            }
        }
        return false;
    }

    // The 2 MiB blocks (mergeRanges) joined until at most MAX_BLOCKS remain: each time the two neighbours with the
    // smallest gap, where the gap lies inside one /memory range and touches nothing this device tree reserves (the
    // loader's window, /chosen's initrd, /memreserve/, every /reserved-memory child, no-map or not). A joined gap
    // becomes no-map too: only more memory is withheld, never less, and every secure range stays inside a block.
    // Refuses (NoRoomException, before anything is loaded) when no joinable gap is left above MAX_BLOCKS, or when a
    // block overlaps a range the next kernel has reserved already (it would refuse that block whole and leave its
    // secure pages mapped). The same rule and messages as the host's jump script.
    Joined joinBlocks(List<long[]> merged) throws IOException {
        List<long[]> m = new ArrayList<long[]>();
        long s0 = 0;
        for (long[] b : merged) {
            m.add(new long[] {b[0], b[1]});
            s0 += b[1] - b[0];
        }
        int n0 = m.size();
        List<long[]> mem = new ArrayList<long[]>(regPairs(kidLike(root, "memory")));
        Collections.sort(mem, new Comparator<long[]>() {
            @Override
            public int compare(long[] x, long[] y) {
                return x[0] != y[0] ? Long.compare(x[0], y[0]) : Long.compare(x[1], y[1]);
            }
        });
        List<long[]> memj = new ArrayList<long[]>();
        for (long[] r : mem) {
            if (!memj.isEmpty() && r[0] <= memj.get(memj.size() - 1)[1]) {
                long[] last = memj.get(memj.size() - 1);
                last[1] = Math.max(last[1], r[1]);
            } else {
                memj.add(new long[] {r[0], r[1]});
            }
        }
        List<long[]> busy = new ArrayList<long[]>();
        busy.add(new long[] {WINDOW_LO, WINDOW_HI});
        Node ch = kidLike(root, "chosen");
        Prop is = ch == null ? null : ch.prop("linux,initrd-start");
        Prop ie = ch == null ? null : ch.prop("linux,initrd-end");
        if (is != null && ie != null && is.value.length == 8 && ie.value.length == 8) {
            busy.add(new long[] {cellsToLong(is.value), cellsToLong(ie.value)});
        }
        ByteBuffer rv = ByteBuffer.wrap(rsvmap);
        for (int o = 0; o + 16 <= rsvmap.length; o += 16) {
            long a = rv.getLong(o), n = rv.getLong(o + 8);
            if (a == 0 && n == 0) {
                break;
            }
            busy.add(new long[] {a, a + n});
        }
        Node rm = node("/reserved-memory");
        if (memj.isEmpty() || rm == null) {
            throw new IOException("ionsec: cannot read /memory or /reserved-memory from the device tree");
        }
        List<long[]> nomap = new ArrayList<long[]>();
        for (Node k : rm.kids) {
            if (k.name.equals("qkx-ionsec")) {
                continue;
            }
            (k.prop("no-map") != null ? nomap : busy).addAll(regPairs(k));
        }
        List<long[]> walls = new ArrayList<long[]>(busy);
        walls.addAll(nomap);
        while (m.size() > MAX_BLOCKS) {
            int best = -1;
            long bestGap = 0;
            for (int i = 0; i + 1 < m.size(); i++) {
                long a = m.get(i)[1], b = m.get(i + 1)[0];
                boolean inMem = false;
                for (long[] r : memj) {
                    inMem |= r[0] <= a && b <= r[1];
                }
                if (!inMem || hit(a, b, walls)) {
                    continue;
                }
                if (best < 0 || b - a < bestGap) {
                    best = i;
                    bestGap = b - a;
                }
            }
            if (best < 0) {
                throw new NoRoomException("ionsec: cannot merge " + n0 + " blocks to <= " + MAX_BLOCKS
                        + " (no joinable gap left at " + m.size() + ")");
            }
            m.get(best)[1] = m.remove(best + 1)[1];
        }
        StringBuilder bad = new StringBuilder();
        long s1 = 0;
        for (long[] b : m) {
            s1 += b[1] - b[0];
            if (hit(b[0], b[1], busy)) {
                bad.append(' ').append("0x").append(Long.toHexString(b[0])).append("-0x").append(Long.toHexString(b[1]));
            }
        }
        if (bad.length() > 0) {
            throw new NoRoomException("ionsec: block(s) overlap a reserved range and would stay mapped:" + bad);
        }
        return new Joined(m, n0, (s1 - s0) >> 20);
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

    static final String CHARGER = "oculus,hollywood-charger-status", PACK_AGE = "oculus,pack-age-state";

    // The battery pack's age state as Android's gauge driver gives it, "0" to "4", as a cell in the charger's node,
    // where fdtput puts a new property (first). One that is there already goes first, in every case. False, and none
    // left in the tree, for anything else (null: not known) or without exactly one such node: Linux's charger driver
    // then takes the pack for the oldest.
    boolean setPackAge(String state) {
        dropPackAge(root);
        if (state == null || !state.matches("[0-4]")) {
            return false;
        }
        List<Node> found = new ArrayList<Node>();
        compatible(root, CHARGER, found);
        if (found.size() != 1) {
            return false;
        }
        found.get(0).props.add(0, new Prop(PACK_AGE, new byte[] {0, 0, 0, (byte) (state.charAt(0) - '0')}));
        return true;
    }

    private static void dropPackAge(Node n) {
        for (int i = n.props.size() - 1; i >= 0; i--) {
            if (n.props.get(i).name.equals(PACK_AGE)) {
                n.props.remove(i);
            }
        }
        for (Node k : n.kids) {
            dropPackAge(k);
        }
    }

    static final String UFS = "qcom,sm8250-ufshc", POWER_CYCLE = "oculus,power-cycle-at-probe";
    static final String ALWAYS_ON = "regulator-always-on";

    // Linux switches the storage chip's own supplies, VCC and VCCQ, off and on once before it starts the chip. The
    // regulator core refuses that for a supply that is always on, so those two lose the mark. Only for a chip that
    // does not start without it. False, and nothing changed, if the device tree is not laid out as expected.
    boolean setStoragePowerCycle() {
        List<Node> ufs = new ArrayList<Node>();
        compatible(root, UFS, ufs);
        if (ufs.size() != 1 || ufs.get(0).prop(POWER_CYCLE) != null) {
            return false;
        }
        List<Node> supplies = new ArrayList<Node>();
        for (String s : new String[] {"vcc-supply", "vccq-supply"}) {
            Prop p = ufs.get(0).prop(s);
            if (p == null || p.value.length != 4) {
                return false;
            }
            int before = supplies.size();
            phandle(root, p.value, supplies);
            if (supplies.size() != before + 1 || supplies.get(before).prop(ALWAYS_ON) == null) {
                return false;
            }
        }
        for (Node n : supplies) {
            n.props.remove(n.prop(ALWAYS_ON));
        }
        ufs.get(0).props.add(0, new Prop(POWER_CYCLE, new byte[0]));
        return true;
    }

    private static void phandle(Node n, byte[] want, List<Node> out) {
        Prop p = n.prop("phandle");
        if (p != null && Arrays.equals(p.value, want)) {
            out.add(n);
        }
        for (Node k : n.kids) {
            phandle(k, want, out);
        }
    }

    private static void compatible(Node n, String want, List<Node> out) {
        Prop c = n.prop("compatible");
        if (c != null && strings(c).contains(want)) {
            out.add(n);
        }
        for (Node k : n.kids) {
            compatible(k, want, out);
        }
    }

    // The display panel's compatible, as the panel driver's description of each panel has it. The APK's device tree has
    // the one no driver takes, "oculus,hollywood-panel".
    static final Pattern PANEL = Pattern.compile("oculus,hollywood-([a-z0-9-]+-)?panel");

    // The panel node's compatible set to WANT, this headset's panel's. Refuses unless WANT is one of a panel and exactly
    // one node has such a compatible, that one alone: the driver would send a wrong panel another one's registers.
    void setPanel(String want) throws IOException {
        Matcher m = PANEL.matcher(want == null ? "" : want);
        if (!m.matches() || m.group(1) == null) {
            throw new IOException("not a display panel's compatible: " + want);
        }
        List<Node> found = new ArrayList<Node>();
        panels(root, found);
        if (found.size() != 1) {
            throw new IOException("the device tree has " + found.size() + " display panels, not one");
        }
        List<Prop> props = found.get(0).props;
        for (int i = 0; i < props.size(); i++) {
            if (props.get(i).name.equals("compatible")) {
                if (strings(props.get(i)).size() != 1) {
                    throw new IOException("the display panel's node has more than one compatible");
                }
                props.set(i, new Prop("compatible", (want + "\0").getBytes(ASCII)));
            }
        }
    }

    private static void panels(Node n, List<Node> out) {
        Prop c = n.prop("compatible");
        if (c != null) {
            for (String s : strings(c)) {
                if (PANEL.matcher(s).matches()) {
                    out.add(n);
                    break;
                }
            }
        }
        for (Node k : n.kids) {
            panels(k, out);
        }
    }

    private static List<String> strings(Prop p) {
        return Arrays.asList(new String(p.value, ASCII).split("\0"));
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
