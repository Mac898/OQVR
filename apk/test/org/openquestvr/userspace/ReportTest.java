// SPDX-License-Identifier: GPL-3.0-or-later
//
// The report's pure parts on the plain JDK: the redaction (the headset's oqvr-report rules, line for line, and the
// user's own secrets), after.sh's output read back into sections, the result line (a cold reset, a warm return, a
// panic), the zip's entries, and the firmware and calibration scan's warnings. Run by in-container.sh before the APK
// is built; any failure fails the build.
package org.openquestvr.userspace;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.StringReader;
import java.nio.charset.Charset;
import java.nio.file.Files;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public final class ReportTest {
    private static int failures;
    private static final Charset U = Charset.forName("UTF-8");

    private static void expect(boolean ok, String what) {
        if (!ok) {
            failures++;
            System.out.println("FAIL " + what);
        }
    }

    private static void eq(String got, String want, String what) {
        expect(got.equals(want), what + ": got [" + got + "] want [" + want + "]");
    }

    // The same cases as the headset's redaction tests (each output is what oqvr-report --redact prints).
    private static void patterns() {
        eq(Redact.line("wlan0 addr 02:51:4b:58:00:01 up"), "wlan0 addr xx:xx:xx:xx:xx:xx up", "mac");
        eq(Redact.line("inet 192.168.1.23/24 gw 192.168.1.1"), "inet <ipv4>/24 gw <ipv4>", "ipv4");
        eq(Redact.line("usb 10.42.0.2 peer 10.42.0.1 any 0.0.0.0 lo 127.0.0.1 mask 255.255.255.0"),
                "usb 10.42.0.2 peer 10.42.0.1 any 0.0.0.0 lo 127.0.0.1 mask 255.255.255.0", "ipv4 kept");
        eq(Redact.line("version 6.18.55.1 and 1.2.3.4.5"), "version <ipv4> and 1.2.3.4.5", "a five-part number kept");
        eq(Redact.line("addr fe80::1234:5678:9abc:def0 scope link"), "addr <ipv6> scope link", "ipv6");
        eq(Redact.line("t=12:34:56 ok"), "t=12:34:56 ok", "a time is not ipv6");
        // public addresses in every position: after a word and a colon, after dots, before letters, with a port
        eq(Redact.line("connect 8.8.8.8:9757 to...203.0.113.7 x=1.1.1.1."), "connect <ipv4>:9757 to...<ipv4> x=<ipv4>.",
                "public ipv4 anywhere");
        eq(Redact.line("inet6:2001:db8::1 addr:2606:4700:4700::1111 ipv6:fe80::1"),
                "inet6:<ipv6> addr:<ipv6> ipv6:<ipv6>", "ipv6 after a word and a colon");
        eq(Redact.line("[2001:db8::1]:9757 2001:db8::1x fe80::1%wlan0 v6=2a00:1450:4001:82a::200e,"),
                "[<ipv6>]:9757 <ipv6>x <ipv6>%wlan0 v6=<ipv6>,", "ipv6 with brackets, letters, zone, comma");
        eq(Redact.line("full 2001:0db8:0000:0000:0000:ff00:0042:8329 mapped ::ffff:8.8.8.8"),
                "full <ipv6> mapped <ipv6><ipv4>", "ipv6 full and v4-mapped");
        eq(Redact.line("Foo::Bar xrt::auxiliary std::string ::1 19:00:07 v1.2.3.4.5.6"),
                "Foo::Bar xrt::auxiliary std::string ::1 19:00:07 v1.2.3.4.5.6", "C++ names, ::1, times, versions kept");
        eq(Redact.line("ssid=\"HomeNet\" freq=2412"), "ssid=<ssid>", "ssid quoted");
        eq(Redact.line("Trying to associate with SSID 'HomeNet'"), "Trying to associate with SSID '<ssid>'",
                "ssid single quotes");
        eq(Redact.line("ssid: Home Net"), "ssid=<ssid>", "ssid rest of line");
        eq(Redact.line("found my-pc.local on lan"), "found <host>.local on lan", "local host");
        eq(Redact.line("server=my.box.example port 9757"), "host=<host> port 9757", "server=");
        eq(Redact.line("pairing PIN 123456 shown"), "pairing PIN <pin> shown", "pin");
        eq(Redact.line("stage init ok mode=autonomous t=0.19s"), "stage init ok mode=autonomous t=0.19s", "plain");
    }

    private static void secrets() throws Exception {
        File d = Files.createTempDirectory("oqvr-report-test").toFile();
        WifiCredential.store(d, "TestNet Home", "correct horse battery");
        String psk = WifiCredential.hex(WifiCredential.psk("TestNet Home", "correct horse battery"));
        String hash = "$6$rounds=100000$abcdefghijklmnop$" + repeat("Q", 86);
        FileOutputStream o = new FileOutputStream(new File(d, RootPassword.FILE));
        o.write((hash + "\n").getBytes(U));
        o.close();
        byte[] host = SshSettings.newHostKeyFile(new SecureRandom());
        SshSettings.store(d, SshSettings.HOST, host);
        byte[] wv = WivrnKey.newKeyFile(new SecureRandom());
        SshSettings.store(d, WivrnKey.FILE, wv);
        List<String> s = Report.secrets(d);
        expect(s.containsAll(WivrnKey.secrets(wv)) && !WivrnKey.secrets(wv).isEmpty(), "the pairing key is a secret");
        expect(s.contains(psk), "the derived key is a secret");
        expect(s.contains("TestNet Home") && s.contains(WifiCredential.hex("TestNet Home".getBytes(U))),
                "the network name (text and hex) is a secret");
        expect(s.contains(hash), "the password hash is a secret");
        expect(s.contains(WifiCredential.hex(host)), "the host key file is a secret");
        Redact r = new Redact(s);
        String in = "psk=" + psk + "\njoined TestNet Home\n" + hash + "\nkey " + WifiCredential.hex(host)
                + "\nseed " + SshSettings.base64(Arrays.copyOfRange(host, host.length - 64, host.length - 32)) + "\n"
                + new String(wv, U);
        String out = r.text(in);
        for (String x : s) {
            expect(!out.contains(x), "secret replaced: " + x.length() + " chars");
        }
        expect(out.split("\n").length == 9, "line count kept");
        eq(r.text("a\u0000b\u001bc\td\n"), "abc\td\n", "control characters dropped");
    }

    // Short network names (whole words only), the escaped forms logs print, the install path, the inode numbers, the
    // SSH fingerprints.
    private static void more() throws Exception {
        File d = Files.createTempDirectory("oqvr-report-more").toFile();
        WifiCredential.store(d, "ab", "correct horse battery");
        Redact r = new Redact(Report.secrets(d));
        eq(r.text("joined ab ok; tab and abc stay\n"), "joined <secret> ok; tab and abc stay\n", "a short SSID");
        eq(r.text("ssid hex 6162 / 6162\n"), "ssid hex <secret> / <secret>\n", "a short SSID's hex");
        File e = Files.createTempDirectory("oqvr-report-more").toFile();
        WifiCredential.store(e, "Caf\u00e9 \"5\"", "correct horse battery");
        r = new Redact(Report.secrets(e));
        String esc = r.text("CTRL-EVENT-X net Caf\\xc3\\xa9 \\\"5\\\" reason\n"
                + "scan: Caf\\xc3\\xa9 \"5\"\nHEX 436166C3A920223522\n");
        expect(!esc.contains("Caf"), "escaped SSID forms redacted: " + esc);
        expect(!esc.contains("436166C3A920223522"), "upper-case hex redacted: " + esc);
        String inst = new Redact(new ArrayList<String>()).text(
                "apk /data/app/~~Zx9_kQ1-Ab==/org.openquestvr.userspace-Q2k==/base.apk\napk_ino 123456\n"
                + "OQVR_LAUNCH ok apk installed base.apk, 100 bytes, inode 4711\n"
                + "quest_kexec: handoff: extra ino=99 size=5 apk_ino=77\n");
        eq(inst, "apk /data/app/<install>\napk_ino <ino>\nOQVR_LAUNCH ok apk installed base.apk, 100 bytes, inode <ino>\n"
                + "quest_kexec: handoff: extra ino=<ino> size=5 apk_ino=<ino>\n", "install path and inodes");
        byte[] host = SshSettings.newHostKeyFile(new SecureRandom());
        SshSettings.store(d, SshSettings.HOST, host);
        String fp = SshSettings.fingerprint(SshSettings.hostPublicBlob(host));
        String line = SshSettings.publicLine(SshSettings.hostPublicBlob(host));
        r = new Redact(Report.secrets(d));
        String out = r.text("host key " + fp + "\nknown_hosts: x " + line + "\nbare " + fp.substring(7) + "\n");
        expect(!out.contains(fp.substring(7)) && !out.contains(line.substring(12)), "host key fingerprint redacted: " + out);
    }

    private static String repeat(String x, int n) {
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < n; i++) {
            b.append(x);
        }
        return b.toString();
    }

    private static void sections() throws Exception {
        String out = "noise\nOQVR_REPORT_BEGIN pstore-console-ramoops-0\n|[ 1.0] hello 192.168.0.9\n|\n\n"
                + "OQVR_REPORT_END pstore-console-ramoops-0\nOQVR_REPORT_BEGIN pstore-pmsg-ramoops-0\n"
                + "|oqvr 0 stage init ok mode=autonomous t=0.19s\n|oqvr 215 return: return-android requested\n"
                + "OQVR_REPORT_END pstore-pmsg-ramoops-0\nOQVR_REPORT_BEGIN bad/name\n|x\nOQVR_REPORT_END bad/name\n"
                + "OQVR_REPORT_DONE 0\n";
        LinkedHashMap<String, String> sec = Report.parse(new StringReader(out));
        eq(sec.get("pstore-console-ramoops-0"), "[ 1.0] hello 192.168.0.9\n\n", "section text");
        expect(sec.containsKey("bad_name"), "names made safe");
        eq(sec.get("after-sh-result"), "after.sh 0\n", "done line");
        String sum = Report.summary(sec);
        expect(sum.startsWith("a log from the last session, without the return marker"), "no marker: " + sum);
        expect(sum.contains("return: return-android requested") && sum.contains("last stage line: stage init ok")
                && sum.contains("reason: a return request without a reason"), "summary lines: " + sum);
        sec.put("pstore-console-ramoops-0", "x OQVR-BOOT-WARM-MARKER 1234 5.0\n");
        expect(Report.summary(sec).startsWith("the last session returned to Android (warm reset)"), "warm");
        sec.put("pstore-console-ramoops-0", "Kernel panic - not syncing: test\n");
        expect(Report.summary(sec).startsWith("the last session ended in a kernel panic"), "panic");
        LinkedHashMap<String, String> cold = Report.parse(new StringReader(
                "OQVR_REPORT_BEGIN pstore-count\n|files 0\nOQVR_REPORT_END pstore-count\nOQVR_REPORT_DONE 0\n"));
        expect(Report.summary(cold).startsWith("no log from the last session (cold reset"), "cold");

        Map<String, String> e = new LinkedHashMap<String, String>();
        e.put("README", Report.readme("x"));
        e.put("pstore-console-ramoops-0", sec.get("pstore-console-ramoops-0") + "ip 192.168.0.9\n");
        byte[] zip = Report.zip("oqvr-report-test", e, new Redact(new ArrayList<String>()), 0L);
        ZipInputStream z = new ZipInputStream(new ByteArrayInputStream(zip));
        List<String> names = new ArrayList<String>();
        ZipEntry ze;
        String text = "";
        while ((ze = z.getNextEntry()) != null) {
            names.add(ze.getName());
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = z.read(buf)) > 0) {
                b.write(buf, 0, n);
            }
            text += new String(b.toByteArray(), U);
        }
        eq(names.toString(), "[oqvr-report-test/README.txt, oqvr-report-test/pstore-console-ramoops-0.txt]",
                "zip entries");
        expect(text.contains("ip <ipv4>") && !text.contains("192.168.0.9"), "zip redacted");
    }

    private static void collect() {
        String sha = repeat("a", 64);
        String other = repeat("b", 64);
        String out = "OQVR_COLLECT fw qcom/a650_sqe.fw 100 " + sha + " /vendor/firmware/a650_sqe.fw\n"
                + "OQVR_COLLECT fw ath11k/QCA6390/hw2.0/amss.bin 200 " + other + " /x/amss20.bin\n"
                + "OQVR_COLLECT fw-missing qcom/sm8250/oculus/hollywood/venus.b19\n"
                + "OQVR_COLLECT unit calibration/camera_calibration.json 5000\n"
                + "OQVR_COLLECT unit-missing IPD_MIN\nOQVR_COLLECT online 3\nOQVR_COLLECT_END 0\n";
        Map<String, String> known = Collect.known("oqvr-firmware 1\nfw qcom/a650_sqe.fw " + sha
                + "\nfw ath11k/QCA6390/hw2.0/amss.bin " + sha + "\n");
        Collect c = Collect.of(out, known);
        eq(c.lines.get(0), "scan: 3 firmware files, 1 the same as this build's; 1 calibration files present", "head");
        expect(c.warnings.size() == 3, "three warnings: " + c.warnings);
        expect(c.warnings.get(0).contains("Wi-Fi may not start"), "differs warning: " + c.warnings);
        expect(c.warnings.get(1).contains("video decoder"), "missing warning");
        expect(c.warnings.get(2).contains("lens distance"), "calibration warning");
        expect(Collect.of(out, null).lines.get(0).contains("no list of known files"), "no list");
        expect(Collect.of("OQVR_COLLECT_END 1\n", known).warnings.contains("the scan did not finish"), "unfinished");
        expect(Collect.known("garbage") == null, "bad list");
        Map<String, String> none = new HashMap<String, String>();
        expect(Collect.of(out, none).warnings.size() == 2, "empty list: no differs warning");
    }

    // The Bluetooth files by digest only (the name carries the chip's ROM version): known when one file of each kind is
    // on the list's `bt` lines, otherwise unknown naming each unlisted or missing file of the kinds not covered.
    private static void bluetooth() {
        String patch = repeat("c", 64);
        String nvm = repeat("d", 64);
        String other = repeat("e", 64);
        String scan = "OQVR_COLLECT bt qca/htbtfw20.tlv 100 " + patch + " /vendor/bt_firmware/image/htbtfw20.tlv\n"
                + "OQVR_COLLECT bt qca/htnv20.bin 50 " + nvm + " /vendor/bt_firmware/image/htnv20.bin\n"
                + "OQVR_COLLECT_END 0\n";
        String list = "oqvr-firmware 1\nfw qcom/a650_sqe.fw " + repeat("a", 64) + "\nbt " + patch + "\nbt " + nvm
                + "\n";
        Collect c = Collect.of(scan, Collect.known(list), Collect.btKnown(list));
        eq(c.lines.get(1), "Bluetooth firmware: known", "both listed");
        expect(c.warnings.isEmpty(), "known: no warning " + c.warnings);
        expect(!Collect.known(list).containsKey(patch), "bt lines are not file names");
        String half = "oqvr-firmware 1\nbt " + patch + "\nbt " + other + "\n";
        c = Collect.of(scan, Collect.known(half), Collect.btKnown(half));
        eq(c.lines.get(1), "Bluetooth firmware: unknown (qca/htnv20.bin sha256 " + nvm + ")", "NVM not listed");
        expect(c.warnings.size() == 1 && c.warnings.get(0).contains("Bluetooth stays off"), "unknown warns");
        c = Collect.of(scan.replace("htbtfw20", "htbtfw21") + "OQVR_COLLECT bt qca/htbtfw20.tlv 1 " + other + " /x\n",
                Collect.known(list), Collect.btKnown(list));
        eq(c.lines.get(1), "Bluetooth firmware: known", "an extra unlisted patch beside a listed one");
        String miss = "OQVR_COLLECT bt-missing qca/htbtfw??.tlv\nOQVR_COLLECT bt qca/htnv20.bin 50 " + nvm + " /v\n"
                + "OQVR_COLLECT_END 0\n";
        c = Collect.of(miss, Collect.known(list), Collect.btKnown(list));
        eq(c.lines.get(1), "Bluetooth firmware: unknown (qca/htbtfw??.tlv not found)", "patch missing");
        c = Collect.of(scan, null, null);
        expect(c.lines.get(1).startsWith("Bluetooth firmware: unknown (qca/htbtfw20.tlv sha256 " + patch), "no list");
        c = Collect.of("OQVR_COLLECT fw qcom/a650_sqe.fw 1 " + patch + " /v\nOQVR_COLLECT_END 0\n", Collect.known(list),
                Collect.btKnown(list));
        expect(c.lines.size() == 2 && !c.lines.get(0).startsWith("Bluetooth"), "no Bluetooth lines: no summary");
    }

    // Report files are ordered by the app's counter, never by the time in the name: the headset's clock starts again
    // at every boot (a report from an earlier boot can carry a later time).
    private static void order() {
        eq(Report.fileName(7, "20260126-150241"), "oqvr-report-000007-20260126-150241.zip", "file name");
        expect(Report.seq("oqvr-report-000007-20260126-150241.zip") == 7, "seq numbered");
        expect(Report.seq("oqvr-report-20260126-164309.zip") == -1, "seq before the counter");
        expect(Report.seq("notes.txt") == -2, "seq other file");
        expect(Report.seq("oqvr-report-000007-20260126-150241.zip.tmp") == -2, "seq other suffix");
        String[] names = {"oqvr-report-20260126-164309.zip", "oqvr-report-000002-20260126-150241.zip",
            "oqvr-report-20260126-150753.zip", "oqvr-report-000001-20260126-164309.zip", "x.txt",
            "oqvr-report-000010-20260126-150001.zip"};
        List<String> o = Report.oldestFirst(names);
        eq(String.valueOf(o), "[oqvr-report-20260126-150753.zip, oqvr-report-20260126-164309.zip, "
                + "oqvr-report-000001-20260126-164309.zip, oqvr-report-000002-20260126-150241.zip, "
                + "oqvr-report-000010-20260126-150001.zip]", "oldest first");
        expect(Report.next(names, 0) == 11, "next above the files");
        expect(Report.next(names, 40) == 41, "next above the saved counter");
        expect(Report.next(new String[] {"oqvr-report-20260126-164309.zip"}, 0) == 1, "next after old files only");
        expect(Report.next(null, 0) == 1, "next with no directory");
        expect(Report.oldestFirst(null).isEmpty(), "no directory");
    }

    // One session's sections: a console text and pmsg records (each "oqvr N TEXT").
    private static LinkedHashMap<String, String> session(String console, String... pmsg) {
        LinkedHashMap<String, String> sec = new LinkedHashMap<String, String>();
        sec.put("pstore-console-ramoops-0", console);
        StringBuilder b = new StringBuilder("oqvr 0 stage init ok mode=autonomous t=0.19s\n");
        for (String p : pmsg) {
            b.append(p).append('\n');
        }
        sec.put("pstore-pmsg-ramoops-0", b.toString());
        return sec;
    }

    private static final String WARM = "x OQVR-BOOT-WARM-MARKER 1234 5.0\n";

    // Every early-return path's record -> the reason on the screen (Report.screen) and in the summary.
    private static void reasons() throws Exception {
        String rq = "oqvr 215 return: return-android requested";
        String[][] cases = {
            // the power key's return hold (oqvr-sleepd's request line)
            {WARM, rq + ": power key held 4000 ms (the return hold)",
             "the power key was held for the return (power key held 4000 ms (the return hold))"},
            // the menu (oqvr-menud's request line)
            {WARM, rq + ": menu", "Return to Android was chosen in the headset's menu"},
            // the bring-up's storage check
            {WARM, rq + ": storage check: sda5 reads ro=0 (the storage must never be writable)",
             "the storage check found writable storage, so Linux returned at once (sda5 reads ro=0 (the storage "
             + "must never be writable))"},
            // the lobby's fault rule
            {WARM, rq + ": lobby fault: the restarted session ended before its first frame: exit 1 after 3s",
             "the streaming client failed again after a restart, so the lobby returned (the restarted session "
             + "ended before its first frame: exit 1 after 3s)"},
            // a PC tool's plain request (tools/dev return-android, oqvr-ssh return)
            {WARM, rq, "a return request without a reason (a PC tool: tools/dev return-android, or oqvr-ssh return)"},
            // a requester this app does not know: its words as they are
            {WARM, rq + ": something new", "a return request: something new"},
            // the safety monitor (battery, heat, kernel log rules)
            {WARM, "oqvr 300 monitor return: battery capacity 20 % < 25 % on 3 reads in a row\n"
                   + "oqvr 300 return: monitor: battery capacity 20 % < 25 % on 3 reads in a row",
             "the safety monitor returned the headset: battery capacity 20 % < 25 % on 3 reads in a row"},
            // a warm return that fell back to the watchdog: the return's reason, not the fallback's
            {"", rq + ": menu\noqvr 226 reset: return-android requested: menu", "Return to Android was chosen in "
             + "the headset's menu"},
            // the dead-man (a PC-driven boot whose PC went away)
            {"", "oqvr 700 reset: dead-man: no heartbeat for 600s (last 90, oqvr_boot_deadman=600)",
             "the PC's heartbeat stopped (no heartbeat for 600s (last 90, oqvr_boot_deadman=600)); the hardware "
             + "watchdog reset the headset"},
            // no USB controller in a PC-driven boot (after the LED code)
            {"", "oqvr 65 stage usb FAIL no UDC after 60s\noqvr 160 reset: no UDC after 60s",
             "the USB controller did not come up (no UDC after 60s); the hardware watchdog reset the headset; "
             + "first failed step: stage usb FAIL no UDC after 60s"},
            // the init's monitor went silent: the petter stops, the watchdog takes the headset back
            {"", "oqvr 400 watchdog: monitor silent 61s; petting stopped",
             "the init's monitor stopped answering, so the hardware watchdog took the headset back"},
            // the petter could not open the watchdog
            {"", "oqvr 1 watchdog: /dev/watchdog0 could not be opened; nobody pets it after watchdog.open_timeout",
             "nobody could pet the hardware watchdog, so it took the headset back"},
            // the kernel's boot-stall detector (no init started)
            {"[ 60.0] QUEST2-BOOT-STALL: init not started 60 s after boot (system_state 1, PID 1 exec no)\n"
             + "[ 60.1] Kernel panic - not syncing: QUEST2-BOOT-STALL: init not started after 60 s\n", null,
             "the kernel did not start its init within 60 s (a boot stall); its stall detector returned the "
             + "headset"},
            // a kernel panic
            {"[ 12.0] Kernel panic - not syncing: Asynchronous SError Interrupt\n", null,
             "the kernel crashed (a kernel panic: Asynchronous SError Interrupt)"},
            // the init itself ended
            {"[ 3.0] Kernel panic - not syncing: Attempted to kill init! exitcode=0x00000100\n", null,
             "the init ended unexpectedly (a kernel panic)"},
            // a watchdog reset's bark panic after the reset's record: the record is the reason
            {"[ 90.0] Kernel panic - not syncing: watchdog pretimeout event\n",
             "oqvr 60 reset: dead-man: no heartbeat for 120s (last none, oqvr_boot_deadman=120)",
             "the PC's heartbeat stopped (no heartbeat for 120s (last none, oqvr_boot_deadman=120)); the hardware "
             + "watchdog reset the headset"},
            // the handoff refused (no root image): the first failed step, then the user's own return
            {WARM, "oqvr 40 stage root FAIL handoff: refused: userdata partition is writable; keys wiped t=40.1s\n"
                   + "oqvr 41 stage client SKIP needs root (FAIL) t=41.0s\n"
                   + rq + ": power key held 3500 ms (the return hold)",
             "the power key was held for the return (power key held 3500 ms (the return hold)); first failed "
             + "step: stage root FAIL handoff: refused: userdata partition is writable; keys wiped t=40.1s"},
            // nothing recorded
            {"[ 1.0] hello\n", null, "no reason recorded (the log has no return, reset or panic line)"},
        };
        for (String[] c : cases) {
            LinkedHashMap<String, String> sec = c[1] == null ? session(c[0]) : session(c[0], c[1]);
            eq(Report.screen(sec), c[2], "screen reason");
            String sum = Report.summary(sec);
            expect(sum.contains("; reason: " + Report.why(sec).text), "summary carries the reason: " + sum);
        }
        LinkedHashMap<String, String> cold = Report.parse(new StringReader(
                "OQVR_REPORT_BEGIN pstore-count\n|files 0\nOQVR_REPORT_END pstore-count\nOQVR_REPORT_DONE 0\n"));
        expect(Report.screen(cold).startsWith("no log from the last session: a cold reset"), "cold: " + Report.screen(cold));
        // The record the reason came from is in the summary too.
        String sum = Report.summary(session(WARM, rq + ": menu"));
        expect(sum.startsWith("the last session returned to Android (warm reset); reason: Return to Android was chosen")
                && sum.contains("[return: return-android requested: menu]"), "summary record: " + sum);
    }

    // The init's records of the read-write volume's close (init.sh volume_close) -> the words after the volume check.
    private static void volumeClose() {
        String rq = "oqvr 215 return: return-android requested: menu";
        LinkedHashMap<String, String> sec = session(WARM, rq, "oqvr 216 volume: closed");
        eq(Report.why(sec).volume, "closed", "volume closed: record");
        eq(Report.volumeWords(Report.why(sec).volume), "Linux closed it cleanly", "volume closed: words");
        eq(Report.screen(sec), "Return to Android was chosen in the headset's menu", "volume record keeps the reason");
        sec = session(WARM, rq, "oqvr 226 volume: not closed within 10 s");
        eq(Report.volumeWords(Report.why(sec).volume), "Linux had not finished closing it when it returned (10 s); "
                + "the filesystem's journal repairs it when Linux next opens it", "volume not closed in time");
        sec = session(WARM, rq, "oqvr 226 volume: not closed within 10 s", "oqvr 229 volume: closed");
        eq(Report.why(sec).volume, "closed", "volume: the last record wins (a close that ended after the bound)");
        sec = session(WARM, rq, "oqvr 216 volume: close failed: 1 mount(s) of the volume still there; its devices stay");
        eq(Report.volumeWords(Report.why(sec).volume), "Linux could not close it (1 mount(s) of the volume still "
                + "there; its devices stay); the filesystem is checked when Linux next opens it", "volume close failed");
        expect(Report.why(session(WARM, rq)).volume == null, "no volume record: null");
    }

    public static void main(String[] a) throws Exception {
        order();
        reasons();
        volumeClose();
        patterns();
        secrets();
        more();
        sections();
        collect();
        bluetooth();
        System.out.println(failures == 0 ? "ReportTest: PASS" : "ReportTest: " + failures + " FAILED");
        System.exit(failures == 0 ? 0 : 1);
    }
}
