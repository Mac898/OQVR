// SPDX-License-Identifier: GPL-3.0-or-later
//
// The settings file's format and the start's choice (SettingsStore), and the self-check's and delete-storage's text
// (SelfCheck), on the plain JDK: a round trip, every kind of damage, the import of the app's old copy, the base64
// codec against java.util.Base64, and a launch.sh self-check output with a failing battery.
package org.openquestvr.userspace;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Base64;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Random;

public final class StoreTest {
    private static final String SHA = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    private static int fails;

    private static void check(String name, boolean ok) {
        if (!ok) {
            fails++;
            System.out.println("FAIL " + name);
        }
    }

    private static boolean damaged(String text) {
        try {
            SettingsStore.parse(text);
            return false;
        } catch (IllegalArgumentException e) {
            return true;
        }
    }

    // An update from 0.5.0, which kept its settings in the app's storage only: every file and option it had, by the names
    // and values its own source has, is in the first settings file made from them and goes to Linux as it was.
    private static void from050() throws Exception {
        String[] files = {"root_hash", "wpa_supplicant.conf", "authorized_keys", "host_ed25519", "ssh_from", "wivrn_key",
            "pc_address", "pc_autoconnect", "optics.json"};
        String[] switches = {"lobby_autostart", "wifi_off_before_launch", "wifi_restore_after_return",
            "report_after_return", "after_return_at_boot", "usb_debug_shell", "carry_firmware_calibration",
            "lobby_controllers", "lobby_6dof", "mic", "haptics", "proximity"};
        File old = Files.createTempDirectory("oqvr-050").toFile();
        File now = Files.createTempDirectory("oqvr-now").toFile();
        try {
            for (int i = 0; i < files.length; i++) {
                // optics.json as large as 0.5.0 took it
                byte[] b = new byte[files[i].equals("optics.json") ? 65536 : 40 + i];
                java.util.Arrays.fill(b, (byte) ('a' + i));
                Bytes.store(old, files[i], b);
            }
            for (String audio : new String[] {"speaker", "headphone", "off"}) {
                Map<String, Object> prefs = new HashMap<String, Object>();
                for (String k : switches) {
                    // each the other way round than 0.5.0 had it at first
                    prefs.put(k, k.equals("usb_debug_shell"));
                }
                prefs.put("audio", audio);
                SettingsStore.Data d = SettingsStore.fromLocal(old, prefs);
                SettingsStore.Data kept = SettingsStore.parse(SettingsStore.format(d));
                check("0.5.0: every option is kept, " + audio, SettingsStore.prefValues(kept).equals(prefs));
                SettingsStore.toLocal(kept, now);
                for (String n : files) {
                    check("0.5.0: " + n + " is kept", java.util.Arrays.equals(Files.readAllBytes(new File(now, n).toPath()),
                            Files.readAllBytes(new File(old, n).toPath())) && SettingsStore.known(UserBundle.NAMES, n));
                }
                Map<String, String> linux = new LaunchOptions(prefs).files();
                check("0.5.0: the options go to Linux as set", linux.get("client").equals("none\n")
                        && linux.get("usb_shell").equals("on\n") && linux.get("mic").equals("off\n")
                        && linux.get("lobby_6dof").equals("off\n") && linux.get("audio").equals(audio + "\n"));
            }
            for (String k : switches) {
                check("0.5.0: " + k + " starts as it did", SettingsStore.defaultOn(k) != k.equals("usb_debug_shell"));
            }
        } finally {
            for (File dir : new File[] {old, now}) {
                for (File x : dir.listFiles()) {
                    x.delete();
                }
                dir.delete();
            }
        }
        check("0.5.0: its reports count on", Report.next(new String[] {"oqvr-report-000004-20261214-172152.zip"}, 4) == 5);
    }

    public static void main(String[] a) throws Exception {
        Random r = new Random(7);
        for (int n = 0; n < 200; n++) {
            byte[] b = new byte[r.nextInt(70)];
            r.nextBytes(b);
            String e = Base64.getEncoder().encodeToString(b);
            check("b64 " + n, Bytes.base64(b).equals(e) && java.util.Arrays.equals(Bytes.unbase64(e), b));
        }
        for (String bad : new String[] {"A", "AB=C", "@@@@", "AAA=AAAA"}) {
            check("unbase64 refuses " + bad, Bytes.unbase64(bad) == null);
        }

        SettingsStore.Data d = new SettingsStore.Data();
        d.opts.put("mic", "off");
        d.opts.put("audio", "headphone");
        d.files.put("root_hash", "$6$rounds=100000$abc$def\n".getBytes(StandardCharsets.US_ASCII));
        d.files.put("host_ed25519", new byte[] {0, 1, 2, (byte) 255});
        String t = SettingsStore.format(d);
        check("format: header and end line", t.startsWith(SettingsStore.HEADER + "\n") && t.contains("\nend "));
        check("round trip", SettingsStore.parse(t).same(d));

        // Damage: cut short, a changed byte, no header, a bad end line, base64 broken, too large, empty.
        check("damaged: cut short", damaged(t.substring(0, t.length() / 2)));
        check("damaged: a changed byte", damaged(t.replace("opt mic off", "opt mic on ")));
        check("damaged: no header", damaged(t.replace(SettingsStore.HEADER, "oqvr-settings 2")));
        check("damaged: no newline at the end", damaged(t.substring(0, t.length() - 1)));
        check("damaged: empty", damaged(""));
        String body = SettingsStore.HEADER + "\nfile root_hash !!!!\n";
        check("damaged: bad base64", damaged(body + "end " + Bytes.sha256(body.getBytes(StandardCharsets.UTF_8))
                + "\n"));
        body = SettingsStore.HEADER + "\nopt mic\n";
        check("damaged: a malformed line", damaged(body + "end "
                + Bytes.sha256(body.getBytes(StandardCharsets.UTF_8)) + "\n"));
        StringBuilder big = new StringBuilder(SettingsStore.HEADER + "\n");
        while (big.length() <= SettingsStore.MAX) {
            big.append("x 0123456789012345678901234567890123456789\n");
        }
        check("damaged: too large", damaged(big.toString()));
        // Forward-compatible: unknown keys and line kinds have no effect and are kept, a known key's unknown value is left out.
        body = SettingsStore.HEADER + "\nopt future_thing on\nopt mic maybe\nnew line kind\nfile future.bin AAAA\n"
                + "opt haptics off\n";
        SettingsStore.Data f = SettingsStore.parse(body + "end "
                + Bytes.sha256(body.getBytes(StandardCharsets.UTF_8)) + "\n");
        check("unknown keys ignored", f.opts.size() == 1 && "off".equals(f.opts.get("haptics")) && f.files.isEmpty());
        Map<String, Object> op = new HashMap<String, Object>(SettingsStore.prefValues(f));
        op.put(SettingsStore.PREF_OTHER, f.otherText());
        File no = new File("no-such-directory");
        check("unknown lines: the app's copy is the same as the file", SettingsStore.fromLocal(no, op).same(f));
        op.put("mic", Boolean.TRUE);
        String again = SettingsStore.format(SettingsStore.fromLocal(no, op));
        check("unknown lines: still there after a save", again.contains("\nopt mic on\n")
                && again.contains("\nopt future_thing on\n") && again.contains("\nfile future.bin AAAA\n")
                && again.contains("\nnew line kind\n") && !again.contains("maybe"));

        // store.sh's output and the start's choice.
        SettingsStore.Out none = SettingsStore.parseOut("OQVR_STORE_FACT settings_found none\nOQVR_STORE ok read no\n"
                + "OQVR_STORE_END 0\n");
        StringBuilder rd = new StringBuilder("OQVR_STORE_FACT settings_found " + SHA + "\n");
        for (String l : t.split("\n")) {
            rd.append("OQVR_STORE_DATA ").append(l).append('\n');
        }
        SettingsStore.Out there = SettingsStore.parseOut(rd + "OQVR_STORE_END 0\n");
        SettingsStore.Out bad = SettingsStore.parseOut(rd.toString().replace("opt mic off", "opt mic on")
                + "OQVR_STORE_END 0\n");
        SettingsStore.Out failed = SettingsStore.parseOut("OQVR_STORE stop dir /data/misc/oqvr is a link\n"
                + "OQVR_STORE_END 1\n");
        SettingsStore.Out noSu = SettingsStore.parseOut("");
        SettingsStore.Data empty = new SettingsStore.Data();
        check("read: none", SettingsStore.loaded(none).state.equals(SettingsStore.Loaded.NONE));
        check("read: ok", SettingsStore.loaded(there).state.equals(SettingsStore.Loaded.OK)
                && SettingsStore.loaded(there).data.same(d));
        check("read: damaged", SettingsStore.loaded(bad).state.equals(SettingsStore.Loaded.DAMAGED));
        check("read: refused", SettingsStore.loaded(failed).state.equals(SettingsStore.Loaded.FAILED)
                && SettingsStore.loaded(failed).why.contains("link"));
        check("read: no su", SettingsStore.loaded(noSu).state.equals(SettingsStore.Loaded.FAILED));
        check("plan: import the old copy", SettingsStore.plan(SettingsStore.loaded(none), d, false).equals("write"));
        check("plan: fresh", SettingsStore.plan(SettingsStore.loaded(none), empty, false).equals("nothing"));
        check("plan: use the file", SettingsStore.plan(SettingsStore.loaded(there), empty, false).equals("use"));
        check("plan: same", SettingsStore.plan(SettingsStore.loaded(there), d, false).equals("nothing"));
        check("plan: unsaved change wins", SettingsStore.plan(SettingsStore.loaded(there), empty, true)
                .equals("write"));
        check("plan: damaged keeps the copy", SettingsStore.plan(SettingsStore.loaded(bad), d, true).equals("keep"));
        check("plan: unreadable keeps the copy", SettingsStore.plan(SettingsStore.loaded(failed), d, false)
                .equals("keep"));

        // A save, with the read right before it: a reinstalled app's own settings never go over a file it has not taken.
        SettingsStore.Loaded unread = SettingsStore.loaded(failed);
        check("save: nothing is written after a read that failed", SettingsStore.savePlan(unread, false).equals("keep")
                && SettingsStore.savePlan(unread, true).equals("keep"));
        check("save: a kept file wins until this install has taken it",
                SettingsStore.savePlan(SettingsStore.loaded(there), false).equals("use")
                && SettingsStore.savePlan(SettingsStore.loaded(there), true).equals("write"));
        check("save: a write names what was read, and a damaged file is to be kept",
                SettingsStore.writeVerb(SettingsStore.loaded(there)).equals("write " + SHA)
                && SettingsStore.writeVerb(SettingsStore.loaded(bad)).equals("write " + SHA + " keep")
                && SettingsStore.writeVerb(SettingsStore.loaded(none)).equals("write none"));

        // The app's copy: from files and preferences, and back (only FILES names are written or removed).
        File dir = Files.createTempDirectory("oqvr-store").toFile();
        try {
            Bytes.store(dir, "root_hash", "old\n".getBytes(StandardCharsets.US_ASCII));
            Bytes.store(dir, "ssh_from", "10.0.0.0/8\n".getBytes(StandardCharsets.US_ASCII));
            Bytes.store(dir, "client", "lobby\n".getBytes(StandardCharsets.US_ASCII));
            Map<String, Object> prefs = new HashMap<String, Object>();
            prefs.put("mic", Boolean.FALSE);
            prefs.put("audio", "headphone");
            prefs.put("launch_pending", Boolean.TRUE);
            prefs.put("volume_state", "check: ok");
            SettingsStore.Data local = SettingsStore.fromLocal(dir, prefs);
            check("fromLocal: settings only", local.files.keySet().toString().equals("[root_hash, ssh_from]")
                    && local.opts.toString().equals("{audio=headphone, mic=off}"));
            SettingsStore.toLocal(d, dir);
            check("toLocal: files replaced, absent removed, others kept",
                    new String(Files.readAllBytes(new File(dir, "root_hash").toPath()), "US-ASCII")
                            .startsWith("$6$") && !new File(dir, "ssh_from").exists()
                            && new File(dir, "client").exists() && new File(dir, "host_ed25519").length() == 4);
            check("bluetooth: last, on or off", SettingsStore.validOpt("bluetooth", "last")
                    && SettingsStore.validOpt("bluetooth", "on") && !SettingsStore.validOpt("bluetooth", "yes")
                    && SettingsStore.validOpt("audio", "bluetooth"));
            check("the stream's settings: valid values", SettingsStore.validOpt("stream_detail", "140")
                    && !SettingsStore.validOpt("stream_detail", "150") && !SettingsStore.validOpt("stream_detail", "on")
                    && SettingsStore.validOpt("stream_low_delay", "on") && SettingsStore.validOpt("stream_decode_guard", "off")
                    && !SettingsStore.validOpt("stream_decode_guard", "1"));
            check("Wi-Fi power saving: auto, off or on", SettingsStore.validOpt("wifi_power_save", "auto")
                    && SettingsStore.validOpt("wifi_power_save", "off") && SettingsStore.validOpt("wifi_power_save", "on")
                    && !SettingsStore.validOpt("wifi_power_save", "1"));
            Map<String, Object> sp = new HashMap<String, Object>();
            sp.put("stream_detail", "120");
            sp.put("stream_low_delay", Boolean.TRUE);
            sp.put("wifi_power_save", "off");
            SettingsStore.Data st = SettingsStore.parse(SettingsStore.format(SettingsStore.fromLocal(dir, sp)));
            check("the stream's settings: kept in the file and read back", SettingsStore.prefValues(st).equals(sp));
            for (String n : new String[] {"stream_low_delay", "stream_decode_guard", "stream_detail",
                "wifi_power_save"}) {
                check(n + " goes to Linux", SettingsStore.known(UserBundle.NAMES, n));
            }
            Map<String, Object> cp = new HashMap<String, Object>();
            cp.put("wifi_country", "DE");
            SettingsStore.Data cd = SettingsStore.parse(SettingsStore.format(SettingsStore.fromLocal(dir, cp)));
            check("the Wi-Fi country: kept in the file, read back, goes to Linux", SettingsStore.prefValues(cd).equals(cp)
                    && SettingsStore.known(UserBundle.NAMES, "wifi_country"));
            check("the Wi-Fi country: only a country's code", !SettingsStore.validOpt("wifi_country", "de")
                    && !SettingsStore.validOpt("wifi_country", "XX") && !SettingsStore.validOpt("wifi_country", "00"));
            check("a limit for every file that goes to Linux", UserBundle.NAMES.length == UserBundle.LIMITS.length);
            Map<String, Object> pv = SettingsStore.prefValues(d);
            check("prefValues", Boolean.FALSE.equals(pv.get("mic")) && "headphone".equals(pv.get("audio")));
        } finally {
            for (File x : dir.listFiles()) {
                x.delete();
            }
            dir.delete();
        }

        from050();

        // The self-check's lines.
        String sc = "OQVR_LAUNCH ok root uid 0\nOQVR_LAUNCH ok android boot completed\n"
                + "OQVR_LAUNCH stop battery battery 31 %: charge to at least 40 % first\n"
                + "OQVR_LAUNCH ok iomem fine\nOQVR_LAUNCH warn platform a600000.dwc3 not found\n"
                + "OQVR_LAUNCH ok selfcheck done\nOQVR_LAUNCH_END 0\n";
        List<String> lines = SelfCheck.launchChecks(sc);
        check("selfcheck: one line per check", lines.size() == 5);
        check("selfcheck: battery FAIL with value and action", lines.get(2).startsWith("FAIL")
                && lines.get(2).contains("31 %") && lines.get(2).contains("What to do"));
        check("selfcheck: warn", lines.get(4).startsWith("WARNING"));
        check("selfcheck: no END line -> FAIL", SelfCheck.launchChecks("OQVR_LAUNCH ok root uid 0\n").get(1)
                .startsWith("FAIL"));
        check("device", SelfCheck.device("hollywood", "Quest 2").startsWith("PASS")
                && SelfCheck.device("eureka", "Quest 3").startsWith("FAIL"));
        check("os kinds", SelfCheck.os(new String[] {"tested", "version: tested (x)"}).startsWith("PASS")
                && SelfCheck.os(new String[] {"unverified", "WARNING y"}).startsWith("WARNING")
                && SelfCheck.os(new String[] {"unknown", "WARNING z"}).startsWith("WARNING")
                && SelfCheck.os(new String[] {"unsupported", "WARNING w"}).startsWith("FAIL"));
        check("refusal: battery", SelfCheck.refusal("battery", "x")[1].contains("charge"));
        check("refusal: unknown step", SelfCheck.refusal("nothing-known", "x")[0].length() > 0);

        SettingsStore.Out info = SettingsStore.parseOut("OQVR_STORE_FACT free 2147483648\n"
                + "OQVR_STORE_FACT userdata 107374182400\nOQVR_STORE_FACT storage there\n"
                + "OQVR_STORE_FACT entry volume 12884901888 rw-volume.img\n"
                + "OQVR_STORE_FACT entry settings 2048 settings\nOQVR_STORE_FACT entry link 0 odd\n"
                + "OQVR_STORE_FACT storage_bytes 12884903936\nOQVR_STORE_END 0\n");
        String sum = Storage.deleteSummary(info);
        check("delete summary names each with its size", sum.contains("read-write volume, 12.0 GiB")
                && sum.contains("settings, 2.0 KiB") && sum.contains("link named odd") && sum.contains("Total 12.0 GiB"));
        List<String> st = SelfCheck.storage(info, true, true);
        check("storage lines", st.get(0).startsWith("PASS  Free space") && st.get(1).startsWith("PASS  Read-write")
                && st.get(2).startsWith("WARNING  Add-on"));
        SettingsStore.Out lowFree = SettingsStore.parseOut("OQVR_STORE_FACT free 1073741824\n"
                + "OQVR_STORE_FACT userdata 107374182400\nOQVR_STORE_FACT storage none\nOQVR_STORE_END 0\n");
        check("storage: low free space without a volume warns", SelfCheck.storage(lowFree, false, false).get(0)
                .startsWith("WARNING"));
        check("storage: a needed volume that is missing fails, with the need", SelfCheck.storage(lowFree, true, false, 4096)
                .get(1).matches("FAIL.*none.*4\\.0 GiB.*"));
        check("storage: a needed volume that is too small fails, one large enough passes",
                SelfCheck.storage(info, true, false, 16384).get(1).matches("FAIL.*12\\.0 GiB.*16\\.0 GiB.*")
                && SelfCheck.storage(info, true, false, 4096).get(1).startsWith("PASS"));
        check("storage: unreadable fails", SelfCheck.storage(failed, false, false).get(0).startsWith("FAIL"));
        check("checklist: only what a launch needs is missing",
                Checklist.root(false).state == Checklist.MISSING
                && Checklist.storage(Checklist.NONE, true, false).state == Checklist.OPTIONAL
                && Checklist.storage(Checklist.NONE, true, true).state == Checklist.MISSING
                && Checklist.steamVr(Checklist.NONE, true).state == Checklist.OPTIONAL
                && Checklist.pc("").state == Checklist.OPTIONAL);
        check("checklist: what is there but turned off is not ready",
                Checklist.storage(1L << 30, false, false).state == Checklist.OPTIONAL
                && Checklist.steamVr(1L << 30, false).state == Checklist.OPTIONAL
                && Checklist.storage(1L << 30, true, false).state == Checklist.READY);
        check("checklist: a failed self-check shows", Checklist.headset(java.util.Arrays.asList("PASS  a: b",
                "FAIL  c: d")).state == Checklist.MISSING && Checklist.headset(st).state == Checklist.READY);
        check("checklist: sizes from store.sh info", Checklist.stored(info, "volume", Checklist.UNKNOWN) == 12884901888L
                && Checklist.stored(info, "addon", Checklist.THERE) == Checklist.NONE
                && Checklist.stored(failed, "addon", Checklist.THERE) == Checklist.THERE);
        check("size", SettingsStore.size(512).equals("512 bytes") && SettingsStore.size(1536).equals("1.5 KiB"));

        System.out.println(fails == 0 ? "StoreTest: PASS" : "StoreTest: " + fails + " failed");
        System.exit(fails == 0 ? 0 : 1);
    }
}
