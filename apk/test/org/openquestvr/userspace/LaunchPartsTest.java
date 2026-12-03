// SPDX-License-Identifier: GPL-3.0-or-later
//
// The launch's pure parts on the plain JDK: the WPA key derivation against IEEE 802.11i's test vectors, the user
// settings archive read back by a small cpio reader, the device tree read and written back unchanged and with the
// secure-range node added, the range merge, and the manifest text. Run by in-container.sh before the APK is built;
// any failure fails the build.
package org.openquestvr.userspace;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.Charset;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.GZIPInputStream;

public final class LaunchPartsTest {
    private static int failures;
    private static final Charset A = Charset.forName("US-ASCII");

    private static void expect(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        }
    }

    // IEEE 802.11i-2004, H.4.2.
    private static void wpa() throws Exception {
        expect(WifiCredential.hex(WifiCredential.psk("IEEE", "password")).equals(
                "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e"), "psk vector 1");
        expect(WifiCredential.hex(WifiCredential.psk("ThisIsASSID", "ThisIsAPassword")).equals(
                "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af"), "psk vector 2");
        String conf = WifiCredential.conf("IEEE", "password");
        expect(conf.contains("\tssid=49454545\n") && conf.contains("\tkey_mgmt=WPA-PSK\n")
                && !conf.contains("password"), "conf text");
        expect(WifiCredential.check("", "password") != null, "empty name refused");
        expect(WifiCredential.check("net", "short") != null, "short passphrase refused");
        expect(WifiCredential.check("net", "long enough") == null, "passphrase accepted");
    }

    // A newc reader: name -> {mode, data}.
    static Map<String, Object[]> readCpio(byte[] b) {
        Map<String, Object[]> m = new LinkedHashMap<String, Object[]>();
        int p = 0;
        while (p + 110 <= b.length) {
            String h = new String(b, p, 110, A);
            if (!h.startsWith("070701")) {
                break;
            }
            int mode = (int) Long.parseLong(h.substring(14, 22), 16);
            int size = (int) Long.parseLong(h.substring(54, 62), 16);
            int nsize = (int) Long.parseLong(h.substring(94, 102), 16);
            String name = new String(b, p + 110, nsize - 1, A);
            p = (p + 110 + nsize + 3) & ~3;
            byte[] data = Arrays.copyOfRange(b, p, p + size);
            p = (p + size + 3) & ~3;
            if (name.equals("TRAILER!!!")) {
                break;
            }
            m.put(name, new Object[] {mode, data});
        }
        return m;
    }

    private static void bundle(File tmp) throws Exception {
        File d = new File(tmp, "user");
        d.mkdirs();
        write(new File(d, "client"), "lobby\n");
        write(new File(d, "root_hash"), "$6$x$y\n");
        write(new File(d, "unrelated"), "not carried\n");
        byte[] slot = UserBundle.build(d, 32768);
        expect(slot.length == 32768, "slot length");
        GZIPInputStream z = new GZIPInputStream(new ByteArrayInputStream(slot));
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = z.read(buf)) > 0) {
            o.write(buf, 0, n);
        }
        Map<String, Object[]> m = readCpio(o.toByteArray());
        expect(m.keySet().equals(new java.util.LinkedHashSet<String>(Arrays.asList(
                "etc/oqvr/user", "etc/oqvr/user/client", "etc/oqvr/user/root_hash"))), "bundle names " + m.keySet());
        expect((Integer) m.get("etc/oqvr/user")[0] == 040700, "dir mode");
        expect((Integer) m.get("etc/oqvr/user/client")[0] == 0100600, "file mode");
        expect(new String((byte[]) m.get("etc/oqvr/user/client")[1], A).equals("lobby\n"), "client content");
        boolean tailZero = true;
        for (int i = 32000; i < slot.length; i++) {
            tailZero &= slot[i] == 0;
        }
        expect(tailZero, "zero padding");
        write(new File(d, "optics.json"), new String(new char[70000]).replace('\0', 'x'));
        try {
            UserBundle.build(d, 32768);
            expect(false, "an oversized optics file must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
    }

    private static void write(File f, String s) throws IOException {
        FileOutputStream o = new FileOutputStream(f);
        o.write(s.getBytes(A));
        o.close();
    }

    // A small tree written by hand the way dtc lays one out: / { #address-cells; reserved-memory { #address-cells,
    // #size-cells, ranges; a@0 { reg; no-map; } }; chosen { linux,initrd-start; linux,initrd-end; } }.
    static byte[] sampleDtb() {
        String strings = "#address-cells\0#size-cells\0ranges\0reg\0no-map\0linux,initrd-start\0linux,initrd-end\0";
        int sAc = 0, sSc = 15, sRanges = 27, sReg = 34, sNoMap = 38, sStart = 45, sEnd = 64;
        ByteBuffer st = ByteBuffer.allocate(1024);
        node(st, "");
        prop(st, sAc, new byte[] {0, 0, 0, 2});
        node(st, "reserved-memory");
        prop(st, sAc, new byte[] {0, 0, 0, 2});
        prop(st, sSc, new byte[] {0, 0, 0, 2});
        prop(st, sRanges, new byte[0]);
        node(st, "a@80000000");
        prop(st, sReg, ByteBuffer.allocate(16).putLong(0x80000000L).putLong(0x600000L).array());
        prop(st, sNoMap, new byte[0]);
        st.putInt(Fdt.END_NODE);
        st.putInt(Fdt.END_NODE);
        node(st, "chosen");
        prop(st, sStart, new byte[] {0, 0, 0, 0, (byte) 0x93, 0, 0, 0});
        prop(st, sEnd, new byte[] {0, 0, 0, 0, (byte) 0x93, 0, 0x10, 0});
        st.putInt(Fdt.END_NODE);
        st.putInt(Fdt.END_NODE);
        st.putInt(Fdt.END);
        byte[] s = Arrays.copyOf(st.array(), st.position());
        byte[] str = strings.getBytes(A);
        int rsv = 40, offStruct = rsv + 16, offStr = offStruct + s.length, total = offStr + str.length;
        ByteBuffer b = ByteBuffer.allocate(total);
        b.putInt(Fdt.MAGIC).putInt(total).putInt(offStruct).putInt(offStr).putInt(rsv).putInt(17).putInt(16)
                .putInt(0).putInt(str.length).putInt(s.length);
        b.putLong(0).putLong(0).put(s).put(str);
        return b.array();
    }

    private static void node(ByteBuffer st, String name) {
        st.putInt(Fdt.BEGIN_NODE);
        byte[] n = name.getBytes(A);
        st.put(n);
        st.put(new byte[((n.length + 4) & ~3) - n.length]);
    }

    private static void prop(ByteBuffer st, int nameOff, byte[] v) {
        st.putInt(Fdt.PROP).putInt(v.length).putInt(nameOff).put(v);
        st.put(new byte[((v.length + 3) & ~3) - v.length]);
    }

    private static void fdt() throws Exception {
        byte[] in = sampleDtb();
        expect(Arrays.equals(Fdt.parse(in).toBytes(), in), "device tree round trip");
        List<String> r = new ArrayList<String>(Arrays.asList(
                "0x00000001d654e000-0x00000001d6550000", "0x00000001d6400000-0x00000001d64fffff",
                "0x00000000a0000000-0x00000000a01fffff", "0x00000001db204000-0x00000001db205000"));
        List<long[]> m = Fdt.mergeRanges(r);
        expect(m.size() == 3, "merged block count " + m.size());
        expect(m.get(0)[0] == 0xa0000000L && m.get(0)[1] == 0xa0200000L, "block 0");
        expect(m.get(1)[0] == 0x1d6400000L && m.get(1)[1] == 0x1d6600000L, "block 1");
        expect(m.get(2)[0] == 0x1db200000L && m.get(2)[1] == 0x1db400000L, "block 2");
        try {
            Fdt.parse(in).joinBlocks(m);
            expect(false, "a device tree without /memory must be refused by the join");
        } catch (IOException e) {
            expect(e.getMessage().startsWith("ionsec: cannot read /memory"), "join without /memory: " + e.getMessage());
        }
        Fdt f = Fdt.parse(in);
        f.addIonsec(m);
        byte[] out = f.toBytes();
        Fdt g = Fdt.parse(out);
        Fdt.Node n = g.node("/reserved-memory/qkx-ionsec");
        expect(n != null && g.node("/reserved-memory").kids.get(0) == n, "ionsec node first");
        expect(n != null && n.props.get(0).name.equals("no-map") && n.props.get(1).name.equals("reg")
                && n.props.get(1).value.length == 48, "ionsec properties");
        expect(out.length == in.length + 4 + 12 + 4 + 12 + 4 + 12 + 48, "ionsec size " + (out.length - in.length));
        try {
            g.addIonsec(m);
            expect(false, "a second ionsec node must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
        try {
            g.checkLaunchNodes(0x1000);
            expect(false, "missing handoff nodes must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
    }

    private static void manifest() {
        List<LaunchManifest.Entry> e = new ArrayList<LaunchManifest.Entry>();
        e.add(new LaunchManifest.Entry("assets/qkx/rootfs.sqfs", 8192, 100, "ab"));
        String j = LaunchManifest.json("p.q", 3, "1.0-\"x\"", "CD", 999, "ef", e);
        String want = "{\n \"format\": \"qkx-apk-manifest\",\n \"version\": 1,\n \"package\": \"p.q\",\n"
                + " \"versionCode\": 3,\n \"versionName\": \"1.0-\\\"x\\\"\",\n \"signer_cert_sha256\": \"cd\",\n"
                + " \"block_size\": 4096,\n \"apks\": [\n  {\n   \"name\": \"base.apk\",\n   \"size\": 999,\n"
                + "   \"sha256\": \"ef\",\n   \"entries\": [\n    {\n     \"name\": \"assets/qkx/rootfs.sqfs\",\n"
                + "     \"role\": \"payload\",\n     \"fs_type\": \"squashfs\",\n     \"offset\": 8192,\n"
                + "     \"length\": 100,\n     \"sha256\": \"ab\"\n    }\n   ]\n  }\n ]\n}\n";
        expect(j.equals(want), "manifest text");
    }

    public static void main(String[] args) throws Exception {
        File tmp = Files.createTempDirectory("launchparts").toFile();
        wpa();
        bundle(tmp);
        fdt();
        manifest();
        if (failures > 0) {
            System.out.println("LaunchPartsTest: " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("LaunchPartsTest: PASS");
    }
}
