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
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.Reader;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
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
        while ((l = r.readLine()) != null) {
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
                + (w.lastStage != null ? "; last stage line: " + w.lastStage : "");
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
    }

    static final String RETURN_REQUESTED = "return-android requested";
    private static final java.util.regex.Pattern PMSG = java.util.regex.Pattern.compile("oqvr \\S+ (.*)");
    private static final java.util.regex.Pattern STALL =
            java.util.regex.Pattern.compile("QUEST2-BOOT-STALL: init not started ([0-9]+) s");
    private static final java.util.regex.Pattern PANIC =
            java.util.regex.Pattern.compile("Kernel panic - not syncing: ?(.*)");

    static Why why(Map<String, String> sec) {
        Why w = new Why();
        StringBuilder console = new StringBuilder();
        StringBuilder pmsg = new StringBuilder();
        for (Map.Entry<String, String> e : sec.entrySet()) {
            if (e.getKey().startsWith("pstore-") && !e.getKey().equals("pstore-ls")
                    && !e.getKey().equals("pstore-count")) {
                w.files++;
                if (e.getKey().startsWith("pstore-console") || e.getKey().startsWith("pstore-dmesg")) {
                    console.append(e.getValue());
                } else if (e.getKey().startsWith("pstore-pmsg")) {
                    pmsg.append(e.getValue());
                }
            }
        }
        w.console = console.toString();
        if (w.files == 0) {
            w.text = "no log from the last session: a cold reset (the hardware watchdog's bite or the long power-key "
                    + "hold) or no launch since Android started";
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
                if (w.firstFail == null && t.matches("stage \\S+ FAIL.*")) {
                    w.firstFail = t;
                }
            } else if (t.startsWith("return: ")) {
                ret = ret == null ? t : ret;
            } else if (t.startsWith("reset: ")) {
                reset = reset == null ? t : reset;
            } else if (t.startsWith("watchdog: ")) {
                wdt = wdt == null ? t : wdt;
            } else if (t.startsWith("volume: ")) {
                w.volume = t.substring(8);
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

    // The init's record of the read-write volume's close (the text after "volume: ") in words.
    static String volumeWords(String v) {
        if (v.equals("closed")) {
            return "Linux closed it cleanly";
        }
        if (v.startsWith("not closed within ")) {
            return "Linux had not finished closing it when it returned (" + v.substring(18) + "); the filesystem's "
                    + "journal repairs it when Linux next opens it";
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

    // The line for the app's screen after a return: the reason, and the first failed step if there was one.
    static String screen(Map<String, String> sec) {
        Why w = why(sec);
        return w.text + (w.firstFail != null ? "; first failed step: " + w.firstFail : "");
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
        return "open-quest-vr report, made by the app on the headset after the return to Android.\n"
                + "Result: " + summary + "\n"
                + "(reason: why the session ended, from the return's record the headset left in pstore or the\n"
                + "kernel's panic or stall line; first failed step: the first bring-up stage that failed.)\n\n"
                + "pstore-*: the last Linux session's retained log (kernel console, the init's lines, a panic's dump);\n"
                + "power-reasons-*: why the headset came back; android, kernel, battery: the state now;\n"
                + "app-status: the app's status lines (the launch's own lines included); launch-state: what the last\n"
                + "launch recorded; versions: the Android version check; collect: the firmware and calibration scan.\n\n"
                + "Redacted in every file: MAC and IP addresses, SSIDs, host names, PINs, and the app's own secrets\n"
                + "(the Wi-Fi key and network name, the root password's hash, the SSH keys, the pairing key).\n"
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
        List<String> s = new ArrayList<String>();
        String conf = small(new File(userDir, WifiCredential.FILE));
        for (String l : conf.split("\n")) {
            String t = l.trim();
            if (t.startsWith("psk=")) {
                s.add(t.substring(4).replace("\"", ""));
            } else if (t.startsWith("ssid=")) {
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
        String hash = small(new File(userDir, RootPassword.FILE)).trim();
        if (!hash.isEmpty()) {
            s.add(hash);
            int d = hash.lastIndexOf('$');
            if (d > 0 && d + 1 < hash.length()) {
                s.add(hash.substring(d + 1));
            }
        }
        byte[] host = bytes(new File(userDir, SshSettings.HOST), 4096);
        if (host != null && host.length >= 64) {
            s.add(WifiCredential.hex(host));
            byte[] seed = new byte[32];
            System.arraycopy(host, host.length - 64, seed, 0, 32);
            s.add(WifiCredential.hex(seed));
            s.add(SshSettings.base64(seed));
            s.add(SshSettings.base64(host));
            byte[] blob = SshSettings.hostPublicBlob(host);
            if (blob != null) {
                s.add(SshSettings.base64(blob));
                s.addAll(fingerprintForms(SshSettings.fingerprint(blob)));
            }
        }
        s.addAll(WivrnKey.secrets(bytes(new File(userDir, WivrnKey.FILE), WivrnKey.BYTES)));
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
        String hex = WifiCredential.hex(raw);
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
        byte[] b = bytes(f, 65536);
        return b == null ? "" : new String(b, UTF8);
    }

    static byte[] bytes(File f, int max) {
        if (!f.isFile() || f.length() > max) {
            return null;
        }
        try {
            InputStream in = new FileInputStream(f);
            try {
                ByteArrayOutputStream o = new ByteArrayOutputStream();
                byte[] b = new byte[8192];
                int n;
                while ((n = in.read(b)) > 0) {
                    o.write(b, 0, n);
                }
                return o.toByteArray();
            } finally {
                in.close();
            }
        } catch (IOException e) {
            return null;
        }
    }
}
