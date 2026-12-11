// SPDX-License-Identifier: GPL-3.0-or-later
//
// The launch's pure parts on the plain JDK: the WPA key derivation against IEEE 802.11i's test vectors, the SSH
// settings (ed25519 against RFC 8032's vectors, ssh_from, authorized_keys), the user settings archive read back by a
// small cpio reader, the device tree read and written back unchanged and with the
// secure-range node added, the range merge, the reserved-memory list, the manifest text (also with the firmware list
// and the loader's extra file), the user's files archive, the PC address setting, the parsing of Android's saved Wi-Fi
// networks and the read-write volume screen's parts. Run by in-container.sh before the APK is built;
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
                && conf.contains("\tieee80211w=1\n")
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

    private static byte[] gunzip(byte[] gz) throws IOException {
        GZIPInputStream z = new GZIPInputStream(new ByteArrayInputStream(gz));
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = z.read(buf)) > 0) {
            o.write(buf, 0, n);
        }
        return o.toByteArray();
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
        // the sound and sensor switches ride along, each 0600, each at most 16 bytes
        String[][] sw = {{"audio", "speaker\n"}, {"mic", "on\n"}, {"haptics", "on\n"}, {"proximity", "off\n"}};
        for (String[] s : sw) {
            write(new File(d, s[0]), s[1]);
        }
        Map<String, Object[]> m2 = readCpio(gunzip(UserBundle.build(d, 32768)));
        for (String[] s : sw) {
            Object[] e = m2.get("etc/oqvr/user/" + s[0]);
            expect(e != null && (Integer) e[0] == 0100600 && new String((byte[]) e[1], A).equals(s[1]),
                    "switch " + s[0] + " carried");
        }
        write(new File(d, "audio"), "speakerspeakerspeaker\n");
        try {
            UserBundle.build(d, 32768);
            expect(false, "an oversized audio switch must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
        new File(d, "audio").delete();
        write(new File(d, "optics.json"), new String(new char[70000]).replace('\0', 'x'));
        try {
            UserBundle.build(d, 32768);
            expect(false, "an oversized optics file must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
    }

    private static String hex(byte[] b) {
        StringBuilder s = new StringBuilder();
        for (byte x : b) {
            s.append(String.format("%02x", x & 0xff));
        }
        return s.toString();
    }

    private static byte[] unhex(String h) {
        byte[] b = new byte[h.length() / 2];
        for (int i = 0; i < b.length; i++) {
            b[i] = (byte) Integer.parseInt(h.substring(2 * i, 2 * i + 2), 16);
        }
        return b;
    }

    private static boolean fromRefused(String text) {
        try {
            SshSettings.fromText(text);
            return false;
        } catch (IllegalArgumentException e) {
            return true;
        }
    }

    private static boolean keysRefused(String text) {
        try {
            SshSettings.authorizedKeys(text);
            return false;
        } catch (IllegalArgumentException e) {
            return true;
        }
    }

    // The SSH settings: ed25519 public keys from RFC 8032 7.1's test vectors, dropbear's host key layout, the public
    // key line and fingerprint, ssh_from with oqvr-ssh's rules, authorized_keys, base64, and the bundle's order.
    private static void ssh(File tmp) throws Exception {
        String[][] v = {
            {"9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
                "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"},
            {"4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
                "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c"},
            {"c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
                "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025"}};
        for (String[] t : v) {
            expect(hex(SshSettings.ed25519Public(unhex(t[0]))).equals(t[1]), "ed25519 public of " + t[0]);
        }
        byte[] f = SshSettings.hostKeyFile(unhex(v[0][0]));
        expect(hex(f).equals("0000000b7373682d65643235353139" + "00000040" + v[0][0] + v[0][1]), "host key file");
        byte[] blob = SshSettings.hostPublicBlob(f);
        expect(blob != null && hex(blob).equals("0000000b7373682d65643235353139" + "00000020" + v[0][1]), "host blob");
        expect(SshSettings.publicLine(blob).equals(
                "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAINdamAGCsQq31Uv+08lkBzoO4XLz2qYjJa8CGmj3B1Ea"), "public line");
        expect(SshSettings.fingerprint(blob).matches("SHA256:[A-Za-z0-9+/]{43}"), "fingerprint shape");
        f[f.length - 1] ^= 1;
        expect(SshSettings.hostPublicBlob(f) == null, "a host key whose public half does not match is refused");
        expect(SshSettings.hostPublicBlob(new byte[83]) == null, "zeros are no host key");
        byte[] n1 = SshSettings.newHostKeyFile(new java.security.SecureRandom());
        byte[] n2 = SshSettings.newHostKeyFile(new java.security.SecureRandom());
        expect(n1.length == 83 && SshSettings.hostPublicBlob(n1) != null && !Arrays.equals(n1, n2), "new host keys");

        expect(SshSettings.fromText("").equals("") && SshSettings.fromText("  \n ").equals(""), "ssh_from empty");
        expect(SshSettings.fromText("192.168.2.0/24, 10.0.1.0/24\n172.16.0.0/12 10.1.2.3/32")
                .equals("192.168.2.0/24\n10.0.1.0/24\n172.16.0.0/12\n10.1.2.3/32\n"), "ssh_from four");
        expect(fromRefused("10.0.1.0/24 10.0.2.0/24 10.0.3.0/24 10.0.4.0/24 10.0.5.0/24"), "five refused");
        expect(fromRefused("10.0.1.1/24"), "host bits refused");
        expect(fromRefused("8.8.8.0/24"), "public refused");
        expect(fromRefused("10.0.0.0/7"), "prefix 7 refused");
        expect(fromRefused("10.0.0.0/33") && fromRefused("10.0.0.0/08") && fromRefused("10.0.0.0"), "prefix shape");
        expect(fromRefused("10.42.0.0/24") && fromRefused("10.42.0.128/25") && fromRefused("10.0.0.0/8"),
                "USB link overlap refused");
        expect(!fromRefused("10.42.1.0/24") && !fromRefused("10.43.0.0/16"), "next to the USB link accepted");
        expect(fromRefused("192.168.01.0/24") && fromRefused("192.168.256.0/24") && fromRefused("*"), "octets");
        expect(fromRefused("172.15.0.0/16") && fromRefused("172.32.0.0/16") && !fromRefused("172.31.0.0/16"),
                "172.16/12 bounds");
        expect(fromRefused("192.0.0.0/8"), "wider than 192.168/16 refused");

        String pub = SshSettings.publicLine(blob);
        String ak = SshSettings.authorizedKeys("# mine\n\n" + pub + " me@pc\r\n" + pub + "\n");
        expect(ak.equals(SshSettings.KEY_OPTIONS + " " + pub + " me@pc\n" + SshSettings.KEY_OPTIONS + " " + pub + "\n"),
                "authorized_keys text");
        expect(SshSettings.keyFingerprints(ak).size() == 2
                && SshSettings.keyFingerprints(ak).get(0).equals(SshSettings.fingerprint(blob)), "key fingerprints");
        expect(keysRefused("") && keysRefused("# only a comment\n"), "no key refused");
        expect(keysRefused("ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAABAQ== x"), "rsa refused");
        expect(keysRefused("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAINdamAGCsQq31Uv+08lkBzoO4XLz2qYjJa8CGmj3B1E"),
                "short key refused");
        expect(keysRefused("command=\"x\" " + pub), "options refused");
        expect(keysRefused(pub + " a\u0001b"), "control character refused");
        expect(keysRefused("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAINdamAGCsQq31Uv+08lkBzoO4XLz2qYjJa8CGmj3B1Ea==="),
                "bad base64 refused");
        expect(SshSettings.base64(new byte[0]).equals("") && SshSettings.base64("f".getBytes(A)).equals("Zg==")
                && SshSettings.base64("fo".getBytes(A)).equals("Zm8=")
                && SshSettings.base64("foobar".getBytes(A)).equals("Zm9vYmFy"), "base64 vectors");
        expect(Arrays.equals(SshSettings.base64Decode("Zm8="), "fo".getBytes(A))
                && SshSettings.base64Decode("Zm9=") == null && SshSettings.base64Decode("Zm8") == null, "base64 decode");

        File d = new File(tmp, "ssh-user");
        d.mkdirs();
        write(new File(d, "client"), "none\n");
        SshSettings.store(d, SshSettings.FROM, SshSettings.fromText("10.0.1.0/24").getBytes(A));
        SshSettings.store(d, SshSettings.HOST, SshSettings.hostKeyFile(unhex(v[1][0])));
        SshSettings.store(d, SshSettings.KEYS, ak.getBytes(A));
        expect(!new File(d, SshSettings.FROM + ".tmp").exists(), "store leaves no temporary file");
        byte[] slot = UserBundle.build(d, 32768);
        GZIPInputStream z = new GZIPInputStream(new ByteArrayInputStream(slot));
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = z.read(buf)) > 0) {
            o.write(buf, 0, n);
        }
        Map<String, Object[]> m = readCpio(o.toByteArray());
        expect(new ArrayList<String>(m.keySet()).equals(Arrays.asList("etc/oqvr/user", "etc/oqvr/user/client",
                "etc/oqvr/user/authorized_keys", "etc/oqvr/user/host_ed25519", "etc/oqvr/user/ssh_from")),
                "ssh bundle names " + m.keySet());
        expect(new String((byte[]) m.get("etc/oqvr/user/ssh_from")[1], A).equals("10.0.1.0/24\n"), "ssh_from content");
        expect((Integer) m.get("etc/oqvr/user/host_ed25519")[0] == 0100600, "host key mode");
    }

    // The streaming client's pairing key: X448 against RFC 7748 section 6.2, the PEM file's exact form, the parser's
    // refusals, the redaction list, and the key in the settings archive (0600).
    private static void wivrnKey(File tmp) throws Exception {
        String alicePriv = "9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28dd9c9baf574a9419744897391006382a6f127"
                + "ab1d9ac2d8c0a598726b";
        String alicePub = "9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c22c5d9bbc836647241d953d40c5b12da8812"
                + "0d53177f80e532c41fa0";
        expect(hex(WivrnKey.x448(unhex(alicePriv), WivrnKey.BASE)).equals(alicePub), "x448 RFC 7748 6.2 public key");
        byte[] f = WivrnKey.keyFile(unhex(alicePriv));
        String pem = new String(f, A);
        String[] l = pem.split("\n");
        expect(l.length == 4 && l[0].equals("-----BEGIN PRIVATE KEY-----") && l[1].length() == 64 && l[2].length() == 32
                && l[3].equals("-----END PRIVATE KEY-----") && pem.endsWith("\n") && f.length <= WivrnKey.BYTES,
                "pairing key PEM form " + f.length);
        expect(hex(SshSettings.base64Decode(l[1] + l[2])).equals("3046020100300506032b656f043a0438" + alicePriv),
                "pairing key PKCS#8 bytes");
        expect(hex(WivrnKey.privateKey(f)).equals(alicePriv), "pairing key parsed back");
        expect(WivrnKey.privateKey(pem.substring(0, pem.length() - 1).getBytes(A)) != null, "no final new line: ok");
        expect(WivrnKey.privateKey(pem.replace("PRIVATE KEY", "RSA PRIVATE KEY").getBytes(A)) == null, "RSA refused");
        expect(WivrnKey.privateKey(pem.replace("\n-----END", "\nAAAA\n-----END").getBytes(A)) == null, "extra refused");
        expect(WivrnKey.privateKey((pem + "x\n").getBytes(A)) == null, "trailing text refused");
        expect(WivrnKey.privateKey(new byte[0]) == null && WivrnKey.privateKey(null) == null, "empty refused");
        byte[] n1 = WivrnKey.newKeyFile(new java.security.SecureRandom()),
                n2 = WivrnKey.newKeyFile(new java.security.SecureRandom());
        expect(WivrnKey.privateKey(n1) != null && !Arrays.equals(n1, n2), "new pairing keys parse and differ");
        java.util.List<String> s = WivrnKey.secrets(f);
        String pubPem = WivrnKey.publicPem(unhex(alicePriv));
        String[] pl = pubPem.split("\n");
        expect(s.contains(l[1] + l[2]) && s.contains(l[1]) && s.contains(l[2]) && s.contains(alicePriv)
                && s.contains(alicePub) && s.contains(pl[1]) && s.contains(pl[2]) && s.contains(pl[1] + pl[2]),
                "pairing key secrets: private and public encodings");
        expect(WivrnKey.secrets("junk".getBytes(A)).isEmpty(), "no secrets from a non-key");
        File d = new File(tmp, "wvkey");
        SshSettings.store(d, WivrnKey.FILE, f);
        byte[] slot = UserBundle.build(d, 32768);
        GZIPInputStream z = new GZIPInputStream(new ByteArrayInputStream(slot));
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = z.read(buf)) > 0) {
            o.write(buf, 0, n);
        }
        Map<String, Object[]> m = readCpio(o.toByteArray());
        expect(m.containsKey("etc/oqvr/user/wivrn_key") && (Integer) m.get("etc/oqvr/user/wivrn_key")[0] == 0100600
                && Arrays.equals((byte[]) m.get("etc/oqvr/user/wivrn_key")[1], f), "pairing key in the archive, 0600");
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
        expect(Fdt.parse(in).reservedList().equals("oqvr-reserved 1\nr 80000000 600000 a@80000000\n"),
                "reserved-memory list: " + Fdt.parse(in).reservedList());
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

    // The firmware list as an asset and the loader's extra file as a second `apks` element (json.dump, indent 1).
    private static void manifestExtra() {
        List<LaunchManifest.Entry> e = new ArrayList<LaunchManifest.Entry>();
        e.add(new LaunchManifest.Entry("assets/oqvr/firmware.txt", 4096, 10, "aa"));
        e.add(new LaunchManifest.Entry("assets/qkx/rootfs.sqfs", 8192, 100, "ab"));
        List<LaunchManifest.Extra> x = new ArrayList<LaunchManifest.Extra>();
        x.add(new LaunchManifest.Extra("qkx-user.cpio", 512, "cc"));
        String j = LaunchManifest.json("p.q", 3, "v", "CD", 999, "ef", e, x);
        String want = "{\n \"format\": \"qkx-apk-manifest\",\n \"version\": 1,\n \"package\": \"p.q\",\n"
                + " \"versionCode\": 3,\n \"versionName\": \"v\",\n \"signer_cert_sha256\": \"cd\",\n"
                + " \"block_size\": 4096,\n \"apks\": [\n  {\n   \"name\": \"base.apk\",\n   \"size\": 999,\n"
                + "   \"sha256\": \"ef\",\n   \"entries\": [\n    {\n     \"name\": \"assets/oqvr/firmware.txt\",\n"
                + "     \"role\": \"asset\",\n     \"fs_type\": \"raw\",\n     \"offset\": 4096,\n"
                + "     \"length\": 10,\n     \"sha256\": \"aa\"\n    },\n    {\n     \"name\": \"assets/qkx/rootfs.sqfs\",\n"
                + "     \"role\": \"payload\",\n     \"fs_type\": \"squashfs\",\n     \"offset\": 8192,\n"
                + "     \"length\": 100,\n     \"sha256\": \"ab\"\n    }\n   ]\n  },\n  {\n   \"name\": \"qkx-user.cpio\",\n"
                + "   \"size\": 512,\n   \"sha256\": \"cc\",\n   \"entries\": []\n  }\n ]\n}\n";
        expect(j.equals(want), "manifest text with the firmware list and the extra file");
    }

    // The user's files: sorted newc members under firmware/ and persist/ only, 0700/0600, uid 0, a 512-byte end;
    // a bad name, a link or nothing to carry refused or null.
    private static void userFiles(File tmp) throws Exception {
        File src = new File(tmp, "collect");
        for (String d : new String[] {"firmware/qcom", "firmware/ath11k/QCA6390/hw2.0", "persist/calibration"}) {
            new File(src, d).mkdirs();
        }
        write(new File(src, "firmware/qcom/a650_sqe.fw"), "SQE");
        write(new File(src, "firmware/ath11k/QCA6390/hw2.0/amss.bin"), "AMSS!");
        write(new File(src, "persist/calibration/imu_calibration.json"), "{}");
        File out = new File(tmp, "u.cpio");
        UserFiles.Result r = UserFiles.build(src, out);
        byte[] b = Files.readAllBytes(out.toPath());
        expect(r != null && r.files == 3 && r.size == b.length && b.length % 4096 == 0 && b.length >= 8192,
                "user files: 3 files, 4 KiB multiple of at least 8 KiB");
        StringBuilder h = new StringBuilder();
        for (byte x : java.security.MessageDigest.getInstance("SHA-256").digest(b)) {
            h.append(String.format("%02x", x & 0xff));
        }
        expect(r != null && r.sha256.equals(h.toString()), "user files: the sha256 of the bytes written");
        String text = new String(b, "ISO-8859-1");
        int a = text.indexOf("firmware/ath11k\0"), q = text.indexOf("firmware/qcom/a650_sqe.fw\0");
        int p = text.indexOf("persist/calibration/imu_calibration.json\0");
        expect(a > 0 && q > a && p > q && text.contains("TRAILER!!!\0"), "user files: sorted members, trailer");
        expect(text.startsWith("070701") && text.substring(14, 22).equals("000041c0"), "user files: dirs 0700");
        expect(UserFiles.nameOk("firmware/qcom/x.fw") && !UserFiles.nameOk("firmware/../x")
                && !UserFiles.nameOk("etc/x") && !UserFiles.nameOk("firmware/a b") && !UserFiles.nameOk("firmware"),
                "user files: name rules");
        write(new File(src, "persist/bad name"), "x");
        try {
            UserFiles.build(src, out);
            expect(false, "user files: a bad name must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
        new File(src, "persist/bad name").delete();
        Files.createSymbolicLink(new File(src, "persist/link").toPath(), new File(src, "firmware/qcom/a650_sqe.fw")
                .toPath());
        try {
            UserFiles.build(src, out);
            expect(false, "user files: a link must be refused");
        } catch (IOException e) {
            expect(true, "");
        }
        expect(UserFiles.build(new File(tmp, "empty"), out) == null, "user files: nothing collected -> null");
    }

    // Android's saved networks: names and kinds only from `list`, the one passphrase from `psk N`, XML escapes,
    // quoted and hex SSIDs; an unfinished output gives nothing.
    private static void wifiSaved() throws Exception {
        String list = "OQVR_WIFI net 1 psk &quot;Home &amp; Co&quot;\nOQVR_WIFI net 2 sae &quot;Six&quot;\n"
                + "OQVR_WIFI net 3 psk 4142\nOQVR_WIFI net 4 open &quot;Cafe&quot;\nOQVR_WIFI_END 0\n";
        List<WifiSaved.Net> n = WifiSaved.list(list);
        expect(n.size() == 4 && n.get(0).label.equals("Home & Co") && n.get(0).usable(), "wifi saved: quoted name");
        expect(!n.get(1).usable() && n.get(1).kind.equals("sae"), "wifi saved: sae not usable");
        expect(n.get(2).usable() && n.get(2).label.equals("AB"), "wifi saved: hex name");
        expect(WifiSaved.list(list.replace("OQVR_WIFI_END 0\n", "")).isEmpty(), "wifi saved: unfinished -> none");
        String psk = "OQVR_WIFI_PSK 1 &quot;pa&lt;ss&quot;word&quot;\nOQVR_WIFI_END 0\n";
        expect("pa<ss\"word".equals(WifiSaved.passphrase(psk, 1)), "wifi saved: passphrase unescaped");
        expect(WifiSaved.passphrase(psk, 2) == null, "wifi saved: another index -> none");
        String hex = "OQVR_WIFI_PSK 3 " + "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef" + "\n";
        expect(WifiSaved.passphrase(hex, 3).length() == 64, "wifi saved: raw key");
        expect(WifiSaved.passphrase("OQVR_WIFI_PSK 1 &bogus;\n", 1) == null, "wifi saved: bad escape refused");
        expect(WifiSaved.passphrase(psk + psk, 1) == null, "wifi saved: two lines refused");
        byte[] ssid = WifiSaved.ssid("&quot;Home &amp; Co&quot;");
        expect(WifiCredential.conf(ssid, "pa<ss\"word").equals(WifiCredential.conf("Home & Co", "pa<ss\"word")),
                "wifi saved: same network block as typed");
        expect(WifiSaved.ssid("&quot;&quot;") == null && WifiSaved.ssid("xyz") == null, "wifi saved: bad names");
    }

    private static String pcText(String typed) {
        try {
            return PcAddress.text(typed);
        } catch (IllegalArgumentException e) {
            return null;
        }
    }

    // The PC address: the accepted forms and the file text, the refusals (the headset's rule), the archive entry.
    private static void pcAddress(File tmp) throws Exception {
        String[][] good = {{"10.0.1.10", "10.0.1.10:9757\n"}, {" 192.168.1.5:9000 \n", "192.168.1.5:9000\n"},
            {"desk-pc.local", "desk-pc.local:9757\n"}, {"PC1:65535", "PC1:65535\n"}, {"1.0.0.0:1", "1.0.0.0:1\n"},
            {"223.255.255.254", "223.255.255.254:9757\n"}, {"", ""}, {"  ", ""}};
        for (String[] g : good) {
            expect(g[1].equals(pcText(g[0])), "pc_address accepted: '" + g[0] + "' -> " + pcText(g[0]));
        }
        StringBuilder longLabel = new StringBuilder();
        for (int i = 0; i < 64; i++) {
            longLabel.append('a');
        }
        StringBuilder longName = new StringBuilder();
        for (int i = 0; i < 5; i++) {
            longName.append(longLabel.substring(0, 50)).append('.');
        }
        longName.append("xyz");
        String[] bad = {"1.2.3.256", "0.1.2.3", "127.0.0.1", "224.0.0.1", "255.255.255.255", "01.2.3.4", "1.2.3",
            "1.2.3.4.5", "123", "a;reboot", "$(reboot)", "`id`", "a b", "a\"b", "a\\b", "-host", "host-", "a..b", ".a",
            "a.", "a_b", "1.2.3.4:0", "1.2.3.4:65536", "1.2.3.4:", "1.2.3.4:080", "h:1:2", ":9757", "h\nx", "h/x",
            "h%s", "[::1]", "fe80::1", longLabel + ".b", longName.toString()};
        for (String b : bad) {
            expect(pcText(b) == null, "pc_address refused: '" + b + "'");
        }
        expect(pcText(longLabel.substring(1) + ".b") != null, "pc_address: a 63-character label accepted");
        boolean listed = false;
        for (int i = 0; i < UserBundle.NAMES.length; i++) {
            listed |= UserBundle.NAMES[i].equals(PcAddress.FILE) && UserBundle.LIMITS[i] == PcAddress.BYTES;
        }
        expect(listed, "pc_address in the settings archive's names with its limit");
        boolean autoListed = false;
        for (int i = 0; i < UserBundle.NAMES.length; i++) {
            autoListed |= UserBundle.NAMES[i].equals(PcAddress.AUTO_FILE) && UserBundle.LIMITS[i] == PcAddress.AUTO_BYTES;
        }
        expect(autoListed, "pc_autoconnect in the settings archive's names with its limit");
        expect(PcAddress.autoText(true).equals("on\n") && PcAddress.autoText(false).equals("off\n"), "pc_autoconnect text");
        expect(PcAddress.autoOn(null) && PcAddress.autoOn("") && PcAddress.autoOn("on\n") && PcAddress.autoOn("maybe")
                && !PcAddress.autoOn("off\n") && !PcAddress.autoOn(" off extra") && !PcAddress.autoOn("off\tx")
                && PcAddress.autoOn("offline"), "pc_autoconnect read with the headset's rule (default on)");
        File d = new File(tmp, "pc-user");
        d.mkdirs();
        SshSettings.store(d, PcAddress.FILE, PcAddress.text("10.0.1.10").getBytes(A));
        SshSettings.store(d, PcAddress.AUTO_FILE, PcAddress.autoText(false).getBytes(A));
        GZIPInputStream z = new GZIPInputStream(new ByteArrayInputStream(UserBundle.build(d, 32768)));
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        int n;
        while ((n = z.read(buf)) > 0) {
            o.write(buf, 0, n);
        }
        Map<String, Object[]> m = readCpio(o.toByteArray());
        Object[] e = m.get("etc/oqvr/user/pc_address");
        expect(e != null && (Integer) e[0] == 0100600 && new String((byte[]) e[1], A).equals("10.0.1.10:9757\n"),
                "pc_address in the archive, 0600, as stored");
        Object[] ea = m.get("etc/oqvr/user/pc_autoconnect");
        expect(ea != null && (Integer) ea[0] == 0100600 && new String((byte[]) ea[1], A).equals("off\n"),
                "pc_autoconnect in the archive, 0600, as stored");
    }

    // The read-write volume screen's parts: the size, the battery rule, the tool's lines.
    private static void volume() {
        expect("12288".equals(Volume.sizeMib(" 12 ")), "volume: 12 GiB = 12288 MiB");
        expect("1024".equals(Volume.sizeMib("1")) && "32768".equals(Volume.sizeMib("32")), "volume: 1 and 32 GiB");
        expect(Volume.sizeMib("0") == null && Volume.sizeMib("33") == null && Volume.sizeMib("1.5") == null
                && Volume.sizeMib("") == null && Volume.sizeMib("-4") == null && Volume.sizeMib(null) == null,
                "volume: other sizes refused");
        expect(Volume.batteryRefusal(25) == null && Volume.batteryRefusal(100) == null, "volume: 25 % may create");
        expect(Volume.batteryRefusal(24) != null && Volume.batteryRefusal(-1) != null,
                "volume: below 25 % or unknown refused");
        Volume.Result ok = Volume.parse("OQVR_VOLUME info free space: 50000 MiB, 37712 MiB left after the volume\n"
                + "OQVR_VOLUME_FACT ino 1234\nOQVR_VOLUME_FACT nonce 00112233445566778899aabbccddeeff\n"
                + "OQVR_VOLUME ok volume of 12288 MiB: pinned, 3 extents, 6144 groups with every canary\n"
                + "OQVR_VOLUME_END 0\n");
        expect(ok.passed() && "1234".equals(ok.facts.get("ino")) && ok.lines.size() == 2
                && ok.summary().equals("volume of 12288 MiB: pinned, 3 extents, 6144 groups with every canary"),
                "volume: a passing check");
        Volume.Result st = Volume.parse("OQVR_VOLUME stop not enough free space: 1024 MiB free, the volume needs "
                + "12288 MiB and 4096 MiB must stay free\nOQVR_VOLUME_END 1\n");
        expect(!st.passed() && st.summary().startsWith("stopped: not enough free space: 1024 MiB free")
                && st.lines.get(0).startsWith("STOP volume: not enough free space"), "volume: the free-space stop");
        Volume.Result none = Volume.parse("Permission denied\n");
        expect(!none.passed() && none.summary().startsWith("no result"), "volume: no END line");
    }

    public static void main(String[] args) throws Exception {
        File tmp = Files.createTempDirectory("launchparts").toFile();
        pcAddress(tmp);
        wpa();
        bundle(tmp);
        ssh(tmp);
        fdt();
        manifest();
        manifestExtra();
        userFiles(tmp);
        wifiSaved();
        wivrnKey(tmp);
        volume();
        if (failures > 0) {
            System.out.println("LaunchPartsTest: " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("LaunchPartsTest: PASS");
    }
}
