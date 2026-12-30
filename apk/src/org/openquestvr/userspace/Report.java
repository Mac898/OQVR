// SPDX-License-Identifier: GPL-3.0-or-later
//
// The report after the return: after.sh's sections (the last Linux session's retained log, why the headset came back,
// Android's build and the battery) plus the app's own files (its status lines, the last launch's state, the version
// check, the firmware and calibration scan), each redacted (Redact), into one zip in the app's private storage. The
// user downloads it ("Download report") and sends it if they want; the app never sends anything. Plain Java: tested on
// the JDK.
package org.openquestvr.userspace;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.io.Reader;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

final class Report {
    static final int SECTION_MAX = 1 << 21;
    private static final Charset UTF8 = Charset.forName("UTF-8");

    private Report() {
    }

    // after.sh's output: NAME -> text. Lines outside a section and the done line are dropped; a section is capped.
    static LinkedHashMap<String, String> parse(Reader in) throws IOException {
        LinkedHashMap<String, String> out = new LinkedHashMap<String, String>();
        BufferedReader r = new BufferedReader(in);
        String name = null;
        StringBuilder b = null;
        String l;
        while ((l = line(r)) != null) {
            if (name == null) {
                if (l.startsWith("OQVR_REPORT_BEGIN ")) {
                    name = safeName(l.substring(18).trim());
                    b = new StringBuilder();
                } else if (l.startsWith("OQVR_REPORT_DONE ")) {
                    out.put("after-sh-result", "after.sh " + l.substring(17).trim() + "\n");
                }
            } else if (l.equals("OQVR_REPORT_END " + name) || l.startsWith("OQVR_REPORT_END ")) {
                if (!out.containsKey(name)) {
                    out.put(name, b.toString());
                }
                name = null;
            } else if (l.startsWith("|") && b.length() < SECTION_MAX) {
                b.append(l, 1, l.length()).append('\n');
            }
        }
        return out;
    }

    // The next line, ended by a newline only (null at the end). BufferedReader.readLine also ends one at a bare carriage
    // return, which a program's progress output holds: the rest of the line would then lack its `|` and be lost. Such a
    // carriage return is a space here, one right before the newline is dropped.
    private static String line(Reader r) throws IOException {
        StringBuilder b = new StringBuilder();
        int c;
        while ((c = r.read()) >= 0 && c != '\n') {
            b.append((char) c);
        }
        if (c < 0 && b.length() == 0) {
            return null;
        }
        int n = b.length();
        if (n > 0 && b.charAt(n - 1) == '\r') {
            b.setLength(n - 1);
        }
        return b.toString().replace('\r', ' ');
    }

    // Report files: oqvr-report-SEQ-YYYYMMDD-HHMMSS.zip. The headset's clock starts again from the same time at every
    // boot, so neither the time in the name nor the file's mtime orders reports; SEQ, a counter the app keeps, does.
    // Files from before the counter (oqvr-report-YYYYMMDD-HHMMSS.zip) count as older than every numbered one.
    static final String PREFIX = "oqvr-report-";
    private static final java.util.regex.Pattern NUMBERED =
            java.util.regex.Pattern.compile("oqvr-report-([0-9]{1,18})-[0-9]{8}-[0-9]{6}\\.zip");

    // A report file's counter, -1 for a file from before the counter, -2 for anything else.
    static long seq(String name) {
        java.util.regex.Matcher m = NUMBERED.matcher(name);
        if (m.matches()) {
            return Long.parseLong(m.group(1));
        }
        return name.startsWith(PREFIX) && name.endsWith(".zip") ? -1 : -2;
    }

    static String fileName(long seq, String stamp) {
        return PREFIX + String.format(java.util.Locale.ROOT, "%06d", seq) + "-" + stamp + ".zip";
    }

    // The next counter: above the one saved and above every report file still there.
    static long next(String[] names, long saved) {
        long m = Math.max(saved, 0);
        for (int i = 0; names != null && i < names.length; i++) {
            m = Math.max(m, seq(names[i]));
        }
        return m + 1;
    }

    // The report files among names, oldest first (by counter; files from before the counter first, by name).
    static List<String> oldestFirst(String[] names) {
        List<String> l = new ArrayList<String>();
        for (int i = 0; names != null && i < names.length; i++) {
            if (seq(names[i]) >= -1) {
                l.add(names[i]);
            }
        }
        java.util.Collections.sort(l, new java.util.Comparator<String>() {
            @Override
            public int compare(String a, String b) {
                int c = Long.compare(seq(a), seq(b));
                return c != 0 ? c : a.compareTo(b);
            }
        });
        return l;
    }

    // Section and entry names: letters, digits, '-', '.', '_' only.
    static String safeName(String n) {
        String s = n.replaceAll("[^A-Za-z0-9._-]", "_");
        return s.isEmpty() ? "unnamed" : s.length() > 64 ? s.substring(0, 64) : s;
    }

    // The one-line result for the status area and summary.txt: how the session ended, why (Why), the first failed
    // step and the last stage line.
    static String summary(Map<String, String> sec) {
        Why w = why(sec);
        if (w.files == 0) {
            return "no log from the last session (cold reset: a watchdog reset or the long power-key hold, or no "
                    + "launch since Android started)";
        }
        if (w.fresh == Fresh.STALE) {
            return w.text;
        }
        String c = w.console;
        String how;
        if (c.contains("Kernel panic")) {
            how = "the last session ended in a kernel panic";
        } else if (c.contains("OQVR-BOOT-WARM-MARKER")) {
            how = "the last session returned to Android (warm reset)";
        } else {
            how = "a log from the last session, without the return marker";
        }
        return how + "; reason: " + w.text + (w.record != null ? " [" + w.record + "]" : "")
                + (w.firstFail != null ? "; first failed step: " + w.firstFail : "")
                + (w.lobby != null ? "; " + w.lobby : "")
                + (w.lastStage != null ? "; last stage line: " + w.lastStage : "")
                + (w.fresh == Fresh.UNKNOWN && launchTag(sec) != null
                        ? "; not confirmed as this launch's log (it names no launch)" : "");
    }

    // The section the app adds to after.sh's: the tag of its last launch (LaunchNote.ID), which the init
    // writes into Linux's log as `OQVR-BOOT-ID BOOT_ID launch=TAG` at the start and again before the warm return.
    static final String LAUNCH = "launch-id";
    private static final java.util.regex.Pattern BOOT_ID =
            java.util.regex.Pattern.compile("OQVR-BOOT-ID \\S+ launch=([0-9a-z]+)");

    // Whether Linux's log is this launch's. The bootloader keeps a copy of the log memory on the headset's storage
    // and puts the last saved copy back after a reset it does not treat as warm, so the log after the return can be
    // an earlier session's. FRESH: the log names this launch's tag; STALE: it names other launches only (another
    // tag, or `none`: a boot without one); UNKNOWN: the app knows no tag (a launch by an older app) or the log names
    // none (an older init, or a session that ended before the init's first line).
    enum Fresh { FRESH, STALE, UNKNOWN }

    static String launchTag(Map<String, String> sec) {
        String t = sec.get(LAUNCH);
        t = t == null ? "" : t.trim();
        return t.matches("[0-9a-f]{32}") ? t : null;
    }

    static Fresh fresh(String linux, String tag) {
        if (tag == null) {
            return Fresh.UNKNOWN;
        }
        java.util.regex.Matcher m = BOOT_ID.matcher(linux);
        boolean any = false;
        while (m.find()) {
            if (m.group(1).equals(tag)) {
                return Fresh.FRESH;
            }
            any = true;
        }
        return any ? Fresh.STALE : Fresh.UNKNOWN;
    }

    // Why the last session ended, read from after.sh's sections: the pmsg records the init and its programs leave
    // (the return's reason, a watchdog reset's reason, the petter's stop, the stage lines) and the kernel console (the
    // boot-stall detector, a panic). The first that applies, in this order:
    //   "return: WHY"     the init's warm return; WHY names who asked (the power key, the menu, the storage check,
    //                     the lobby, a PC tool) or the safety monitor's rule
    //   "reset: WHY"      a reset through the hardware watchdog (the dead-man, no USB controller in a PC-driven boot,
    //                     a return whose warm reset could not be made)
    //   "watchdog: ..."   the init's watchdog petter stopped (the init's monitor went silent, or the device could
    //                     not be opened): the hardware watchdog took the headset back
    //   QUEST2-BOOT-STALL the kernel did not start the init in time (its stall detector panics and returns)
    //   Kernel panic      the kernel crashed (or the init itself ended)
    static final class Why {
        int files;
        String console = "";
        String text;          // for the user's screen
        String record;        // the log line it comes from, or null
        String firstFail;     // the first "stage NAME FAIL ..." line, or null
        String lastStage;     // the last stage line, or null
        String volume;        // the read-write volume's close at the return (the last "volume: " record), or null
        String pc;            // the PC set in Linux's system menu (PcAddress.take), or null
        String volumeStage;   // stage 2's volume line (its status and text, without "stage volume " and the time)
        String lobby;         // why the lobby did not run: the client stage's FAIL text ("no lobby: ...") or the
                              // client's own exit ("the client exited by itself (rc N)[: the lobby's refusal]"),
                              // the last one
        Fresh fresh = Fresh.UNKNOWN;   // whether the log is this launch's (Fresh)
    }

    static final String RETURN_REQUESTED = "return-android requested";
    private static final java.util.regex.Pattern PMSG = java.util.regex.Pattern.compile("oqvr \\S+ (.*)");
    private static final java.util.regex.Pattern STALL =
            java.util.regex.Pattern.compile("QUEST2-BOOT-STALL: init not started ([0-9]+) s");
    private static final java.util.regex.Pattern PANIC =
            java.util.regex.Pattern.compile("Kernel panic - not syncing: ?(.*)");

    // Whether after.sh's reader read Linux's own zones from RAM (the "linux-log" section says "read: ..."). Then
    // Linux's console is the linux-console section, and Android's console-ramoops and dmesg-ramoops files are
    // Android's own; Linux's pmsg is still Android's pmsg-ramoops file. Without the reader (an older app's launch, or
    // its staged files gone) every pstore file counts, as under the older device tree that put Linux's console there.
    static boolean readerRan(Map<String, String> sec) {
        String l = sec.get("linux-log");
        return l != null && l.startsWith("read: ");
    }

    static Why why(Map<String, String> sec) {
        Why w = new Why();
        StringBuilder console = new StringBuilder();
        StringBuilder pmsg = new StringBuilder();
        boolean reader = readerRan(sec);
        if (reader) {
            // The dump record is not used for the reason: it stays until a newer dump replaces it, so it can be
            // an earlier session's. A panic is in the console too.
            String c = sec.get("linux-console");
            if (c != null && !c.isEmpty()) {
                w.files++;
                console.append(c);
            }
        }
        for (Map.Entry<String, String> e : sec.entrySet()) {
            if (e.getKey().startsWith("pstore-") && !e.getKey().equals("pstore-ls")
                    && !e.getKey().equals("pstore-count")) {
                if (e.getKey().startsWith("pstore-pmsg")) {
                    w.files++;
                    pmsg.append(e.getValue());
                } else if (!reader && (e.getKey().startsWith("pstore-console")
                        || e.getKey().startsWith("pstore-dmesg"))) {
                    w.files++;
                    console.append(e.getValue());
                }
            }
        }
        w.console = console.toString();
        if (w.files == 0) {
            w.text = "no log from the last session: a cold reset (the hardware watchdog's bite or the long power-key "
                    + "hold) or no launch since Android started";
            return w;
        }
        w.fresh = fresh(w.console + "\n" + pmsg, launchTag(sec));
        if (w.fresh == Fresh.STALE) {
            // Nothing of it is this launch's: no reason, stage or volume record is taken from it.
            w.text = "no log from this launch: the log in memory names another launch, so it is an earlier "
                    + "session's (a cold reset, such as the hardware watchdog's bite or the long power-key hold, "
                    + "brings back the last saved copy)";
            return w;
        }
        String ret = null;
        String reset = null;
        String wdt = null;
        for (String l : pmsg.toString().split("\n")) {
            java.util.regex.Matcher m = PMSG.matcher(l.trim());
            if (!m.matches()) {
                continue;
            }
            String t = m.group(1);
            if (t.startsWith("stage ")) {
                w.lastStage = t;
                if (t.startsWith("stage volume ")) {
                    w.volumeStage = t.substring(13).replaceFirst(" t=[0-9.?]+s$", "");
                }
                if (w.firstFail == null && t.matches("stage \\S+ FAIL.*")) {
                    w.firstFail = t;
                }
                if (t.startsWith("stage client FAIL ")) {
                    w.lobby = t.substring(18).replaceFirst(" t=[0-9.?]+s$", "");
                }
            } else if (t.startsWith("client: exited by itself")) {
                w.lobby = "the client " + t.substring(8);
            } else if (t.startsWith("return: ")) {
                ret = ret == null ? t : ret;
            } else if (t.startsWith("reset: ")) {
                reset = reset == null ? t : reset;
            } else if (t.startsWith("watchdog: ")) {
                wdt = wdt == null ? t : wdt;
            } else if (t.startsWith("volume: ")) {
                w.volume = t.substring(8);
            } else if (t.startsWith("pc-address: ")) {
                w.pc = t.substring(12);
            }
        }
        java.util.regex.Matcher stall = STALL.matcher(w.console);
        java.util.regex.Matcher panic = PANIC.matcher(w.console);
        if (ret != null) {
            w.record = ret;
            w.text = explain(ret.substring(8));
        } else if (reset != null) {
            w.record = reset;
            w.text = explain(reset.substring(7)) + "; the hardware watchdog reset the headset";
        } else if (wdt != null) {
            w.record = wdt;
            w.text = wdt.contains("could not be opened")
                    ? "nobody could pet the hardware watchdog, so it took the headset back"
                    : "the init's monitor stopped answering, so the hardware watchdog took the headset back";
        } else if (stall.find()) {
            w.record = stall.group(0);
            w.text = "the kernel did not start its init within " + stall.group(1) + " s (a boot stall); its stall "
                    + "detector returned the headset";
        } else if (panic.find()) {
            String p = panic.group(1).trim();
            w.record = panic.group(0).trim();
            w.text = p.startsWith("Attempted to kill init") ? "the init ended unexpectedly (a kernel panic)"
                    : "the kernel crashed (a kernel panic: " + p + ")";
        } else {
            w.text = "no reason recorded (the log has no return, reset or panic line)";
        }
        return w;
    }

    // Stage 2's volume line (Why.volumeStage) in words: where Linux used the volume, or why it kept to RAM.
    static String volumeStageWords(String v) {
        if (v.startsWith("ok ")) {
            return "Linux used it: " + v.substring(3);
        }
        if (v.startsWith("SKIP ") || v.startsWith("FAIL ")) {
            return "Linux did not use it (" + v.substring(5) + ")";
        }
        return v;
    }

    // The init's record of the read-write volume's close (the text after "volume: ") in words.
    static String volumeWords(String v) {
        if (v.equals("closed")) {
            return "Linux closed it cleanly";
        }
        if (v.startsWith("not mounted in this boot")) {
            return "Linux did not mount it, so there was nothing to close" + v.substring(24);
        }
        if (v.startsWith("close failed: file data may be lost: ")) {
            return "a write to it failed, so something Linux saved in that session may be lost or old ("
                    + v.substring(37) + ")";
        }
        if (v.startsWith("close failed: its set-up had not ended")) {
            return "Linux returned while it was still being prepared (" + v.substring(14) + ")";
        }
        if (v.startsWith("not closed within ")) {
            return "Linux had not finished closing it when it returned (" + v.substring(18) + "); the filesystem's "
                    + "journal repairs it when Linux next opens it";
        }
        if (v.startsWith("close failed: busy: ") && v.contains("(filesystem clean)")) {
            return "a program still had files open on it, so Linux left it mounted but clean (" + v.substring(20)
                    + ")";
        }
        if (v.startsWith("close failed: ")) {
            return "Linux could not close it (" + v.substring(14) + "); the filesystem is checked when Linux next "
                    + "opens it";
        }
        return v;
    }

    // A return or reset reason (the text after "return: " or "reset: ") in words.
    static String explain(String r) {
        if (r.equals(RETURN_REQUESTED)) {
            return "a return request without a reason (a PC tool: tools/dev return-android, or oqvr-ssh return)";
        }
        if (r.startsWith(RETURN_REQUESTED + ": ")) {
            String w = r.substring(RETURN_REQUESTED.length() + 2);
            if (w.startsWith("power key")) {
                return "the power key was held for the return (" + w + ")";
            }
            if (w.equals("menu") || w.startsWith("menu:")) {
                return "Return to Android was chosen in the headset's menu";
            }
            if (w.startsWith("storage check: ")) {
                return "the storage check found writable storage, so Linux returned at once ("
                        + w.substring(15) + ")";
            }
            if (w.startsWith("volume: ")) {
                return "Linux could not use the read-write volume, so it returned (" + w.substring(8) + ")";
            }
            if (w.startsWith("lobby fault: ")) {
                return "the streaming client failed again after a restart, so the lobby returned ("
                        + w.substring(13) + ")";
            }
            return "a return request: " + w;
        }
        if (r.startsWith("monitor: ")) {
            return "the safety monitor returned the headset: " + r.substring(9);
        }
        if (r.startsWith("dead-man: ")) {
            return "the PC's heartbeat stopped (" + r.substring(10) + ")";
        }
        if (r.startsWith("no UDC")) {
            return "the USB controller did not come up (" + r + ")";
        }
        return r;
    }

    // The line for the app's screen after a return: the reason, the first failed step if there was one, and why the
    // lobby did not run if it did not.
    static String screen(Map<String, String> sec) {
        Why w = why(sec);
        return w.text + (w.firstFail != null ? "; first failed step: " + w.firstFail : "")
                + (w.lobby != null ? "; " + w.lobby : "");
    }

    // The zip: README.txt and summary.txt first, then every entry redacted, in the given order.
    static byte[] zip(String folder, Map<String, String> entries, Redact r, long time) throws IOException {
        ByteArrayOutputStream buf = new ByteArrayOutputStream();
        ZipOutputStream z = new ZipOutputStream(buf);
        try {
            for (Map.Entry<String, String> e : entries.entrySet()) {
                ZipEntry ze = new ZipEntry(folder + "/" + safeName(e.getKey()) + ".txt");
                ze.setTime(time);
                z.putNextEntry(ze);
                z.write(r.text(e.getValue()).getBytes(UTF8));
                z.closeEntry();
            }
        } finally {
            z.close();
        }
        return buf.toByteArray();
    }

    static String readme(String summary) {
        return "OQVR report, made by the app on the headset after the return to Android.\n"
                + "Result: " + summary + "\n"
                + "(reason: why the session ended, from the return's record the headset left in pstore or the\n"
                + "kernel's panic or stall line; first failed step: the first bring-up stage that failed.)\n\n"
                + "linux-console, linux-dmesg: the last Linux session's kernel console and its last panic or oops\n"
                + "dump (which can be an earlier session's), read from memory after the return; linux-log: whether\n"
                + "they were read; pstore-pmsg-*: the init's lines; pstore-console-*, pstore-dmesg-*: Android's own\n"
                + "log from before the launch (or Linux's console when linux-log says it was not read);\n"
                + "power-reasons-*: why the headset came back; android, kernel, battery: the state now;\n"
                + "app-status: the app's status lines (the launch's own lines included); launch-state: what the last\n"
                + "launch recorded; launch-id: the last launch's tag, which Linux writes into its log (OQVR-BOOT-ID)\n"
                + "so a log from an earlier session is told apart (the summary says so); versions: the Android\n"
                + "version check; collect: the firmware and calibration scan.\n\n"
                + "Redacted in every file: MAC and IP addresses, SSIDs, host names, PINs, the app's own secrets\n"
                + "(the Wi-Fi key and network name, the root password's hash, the SSH keys, the pairing key), the\n"
                + "PC's name and the names in the SSH keys' comments.\n"
                + "Calibration contents are never read into it. The redaction works on patterns: look through it\n"
                + "before you send it.\n"
                + "Nothing was uploaded: the app has no network access.\n";
    }

    // The exact strings of the user's settings that must never appear in a report: the derived Wi-Fi key and the
    // network name (ssidForms: hex, text, the escaped forms logs print), the root password's hash, the SSH host key
    // (its file as hex, its seed as hex and base64, its public blob and fingerprint), the public keys' base64 and
    // fingerprints (not secret, but they identify the user) and the WiVRn pairing key's encodings with its public
    // key's (WivrnKey.secrets).
    static List<String> secrets(File userDir) {
        List<String> s = networks(userDir);
        String conf = small(new File(userDir, WifiCredential.FILE));
        for (String l : conf.split("\n")) {
            String t = l.trim();
            if (t.startsWith("psk=")) {
                s.add(t.substring(4).replace("\"", ""));
            }
        }
        String hash = small(new File(userDir, RootPassword.FILE)).trim();
        if (!hash.isEmpty()) {
            s.add(hash);
            int d = hash.lastIndexOf('$');
            if (d > 0 && d + 1 < hash.length()) {
                s.add(hash.substring(d + 1));
            }
        }
        byte[] host = Bytes.file(new File(userDir, SshSettings.HOST), 4096);
        if (host != null && host.length >= 64) {
            s.add(Bytes.hex(host));
            byte[] seed = new byte[32];
            System.arraycopy(host, host.length - 64, seed, 0, 32);
            s.add(Bytes.hex(seed));
            s.add(Bytes.base64(seed));
            s.add(Bytes.base64(host));
            byte[] blob = SshSettings.hostPublicBlob(host);
            if (blob != null) {
                s.add(Bytes.base64(blob));
                s.addAll(fingerprintForms(SshSettings.fingerprint(blob)));
            }
        }
        s.addAll(WivrnKey.secrets(Bytes.file(new File(userDir, WivrnKey.FILE), WivrnKey.BYTES)));
        String keys = small(new File(userDir, SshSettings.KEYS));
        for (String l : keys.split("\n")) {
            for (String w : l.trim().split(" +")) {
                if (w.startsWith("AAAA") && w.length() > 20) {
                    s.add(w);
                }
            }
        }
        for (String f : SshSettings.keyFingerprints(keys)) {
            s.addAll(fingerprintForms(f));
        }
        return s;
    }

    // The Wi-Fi network's name in every spelling a log can hold.
    private static List<String> networks(File userDir) {
        List<String> s = new ArrayList<String>();
        for (String l : small(new File(userDir, WifiCredential.FILE)).split("\n")) {
            String t = l.trim();
            if (t.startsWith("ssid=")) {
                String v = t.substring(5);
                if (v.startsWith("\"") && v.endsWith("\"") && v.length() >= 2) {
                    s.addAll(ssidForms(v.substring(1, v.length() - 1).getBytes(UTF8)));
                } else if (v.matches("([0-9a-fA-F]{2})+")) {
                    byte[] raw = new byte[v.length() / 2];
                    for (int i = 0; i < raw.length; i++) {
                        raw[i] = (byte) Integer.parseInt(v.substring(2 * i, 2 * i + 2), 16);
                    }
                    s.addAll(ssidForms(raw));
                }
            }
        }
        return s;
    }

    // The names a report made later must still hide, when a log is older than the settings: those in HAD (a set this
    // made before) and those of the settings now, networks as `n NAME` and other names as `w NAME`. Names only, never a
    // key or a password.
    static Set<String> remember(Set<String> had, File userDir) {
        Set<String> all = new TreeSet<String>(had);
        for (String s : networks(userDir)) {
            all.add("n " + s);
        }
        for (String s : names(userDir)) {
            all.add("w " + s);
        }
        return all;
    }

    // The names of one KIND ("n" or "w") in a set remember() made.
    static List<String> remembered(Set<String> had, String kind) {
        List<String> l = new ArrayList<String>();
        for (String s : had) {
            if (s.startsWith(kind + " ")) {
                l.add(s.substring(2));
            }
        }
        return l;
    }

    // Names of the user's that logs may print, each hidden as a whole word: the PC's host name (and its first label: how
    // the PC calls itself), and what the public keys' comments say (often user@host).
    static List<String> names(File userDir) {
        List<String> n = new ArrayList<String>();
        String pc = small(new File(userDir, PcAddress.FILE)).trim();
        host(n, pc.lastIndexOf(':') >= 0 ? pc.substring(0, pc.lastIndexOf(':')) : pc);
        for (String l : small(new File(userDir, SshSettings.KEYS)).split("\n")) {
            String[] w = l.trim().split(" +");
            for (int i = 0; i + 1 < w.length; i++) {
                if (!w[i].equals(SshSettings.TYPE)) {
                    continue;
                }
                for (int j = i + 2; j < w.length; j++) {
                    int at = w[j].lastIndexOf('@');
                    if (at > 0) {
                        name(n, w[j].substring(0, at));
                        host(n, w[j].substring(at + 1));
                    } else {
                        name(n, w[j]);
                    }
                }
                break;
            }
        }
        return n;
    }

    // Names that tell nobody apart stay readable: the report's own sentences and every log use these words.
    private static final List<String> COMMON = Arrays.asList("root", "localhost", "linux", "pc");

    private static void name(List<String> n, String name) {
        if (!COMMON.contains(name.toLowerCase(Locale.ROOT))) {
            n.add(name);
        }
    }

    // An address in numbers is the patterns' matter (Redact).
    private static void host(List<String> n, String host) {
        if (host.isEmpty() || host.matches("[0-9.]+")) {
            return;
        }
        name(n, host);
        if (host.indexOf('.') > 0) {
            name(n, host.substring(0, host.indexOf('.')));
        }
    }

    // "SHA256:x" and x alone.
    private static List<String> fingerprintForms(String f) {
        List<String> l = new ArrayList<String>();
        l.add(f);
        if (f.startsWith("SHA256:")) {
            l.add(f.substring(7));
        }
        return l;
    }

    // A network name as logs can print it: the hex (lower and upper case), the text, wpa_supplicant's escaped form
    // (printf_encode: \xNN for bytes outside printable ASCII, \" \\ \e \n \r \t) and iw's (\xNN for anything not
    // printable, a backslash, or a space at either end).
    static List<String> ssidForms(byte[] raw) {
        List<String> l = new ArrayList<String>();
        if (raw.length == 0) {
            return l;
        }
        String hex = Bytes.hex(raw);
        l.add(hex);
        l.add(hex.toUpperCase(java.util.Locale.ROOT));
        l.add(new String(raw, UTF8));
        StringBuilder wpa = new StringBuilder();
        StringBuilder iw = new StringBuilder();
        for (int i = 0; i < raw.length; i++) {
            int c = raw[i] & 0xff;
            String x = String.format(java.util.Locale.ROOT, "\\x%02x", c);
            switch (c) {
            case '"':
                wpa.append("\\\"");
                break;
            case '\\':
                wpa.append("\\\\");
                break;
            case 033:
                wpa.append("\\e");
                break;
            case '\n':
                wpa.append("\\n");
                break;
            case '\r':
                wpa.append("\\r");
                break;
            case '\t':
                wpa.append("\\t");
                break;
            default:
                wpa.append(c >= 32 && c < 127 ? String.valueOf((char) c) : x);
            }
            boolean plain = c > 32 && c < 127 && c != '\\';
            boolean space = c == ' ' && i != 0 && i != raw.length - 1;
            iw.append(plain || space ? String.valueOf((char) c) : x);
        }
        for (String f : new String[] {wpa.toString(), iw.toString()}) {
            if (!l.contains(f)) {
                l.add(f);
            }
        }
        return l;
    }

    private static String small(File f) {
        byte[] b = Bytes.file(f, 65536);
        return b == null ? "" : new String(b, UTF8);
    }
}
