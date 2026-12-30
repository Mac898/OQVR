// SPDX-License-Identifier: GPL-3.0-or-later
//
// The user's settings in one root-only file in Android's storage, /data/misc/oqvr/settings, beside the read-write
// volume and the add-on image. It is written through su (the root script assets/oqvr/bin/store.sh), outside the
// app's private data, so the settings stay when the app is removed and a reinstalled app (newer or older) finds them.
//
// The file is the one place the settings are kept; the app's private copy (the files of files/oqvr-user and the
// options in its preferences) is filled from it at every start and written back to it after every change. A change
// made while the file cannot be written (no root, a launch in progress) stays in the app's copy, marked, and is
// written at the next start or change. A missing file is made from the app's copy (an older version kept the
// settings only there: the one import); a damaged one is left as it is until the next change, which keeps it under
// another name (settings.damaged) and writes a new one, and the app uses its own copy (or the defaults) and says so.
// Every write follows a read (savePlan) and names what it found; store.sh replaces nothing else.
//
// Format (text, at most MAX bytes):
//   oqvr-settings 1
//   opt KEY VALUE            an option: one of SWITCHES with on|off, audio with speaker|headphone|bluetooth|off,
//                            bluetooth with last|on|off, stream_detail with 100|120|140, wifi_power_save with
//                            auto|off|on, or wifi_country with a two-letter country code
//   file NAME BASE64         one of FILES (the settings Linux gets as /etc/oqvr/user/NAME), its bytes in base64
//   end SHA256               the sha256 of every byte before this line
// Lines in sorted order, each ending in a newline. Unknown keys, names and line kinds (a newer app may add some) have
// no effect but are kept, and written back at every save, so an older app does not lose them; a known key with a value it cannot take is left out (its default applies). A wrong first line, a bad
// end line, a malformed known line or more than MAX bytes make the whole file damaged.
package org.openquestvr.userspace;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;

final class SettingsStore {
    static final String DIR = "/data/misc/oqvr";
    static final String PATH = DIR + "/settings";
    static final String SCRIPT = "store.sh";
    static final String HEADER = "oqvr-settings 1";
    static final int MAX = 262144;
    // The largest settings file the app keeps in files/oqvr-user (the optics file, 64 KiB, is the largest).
    static final int FILE_MAX = 65536;
    // The files of files/oqvr-user that are the user's settings. The others there are written at every launch from
    // the options (client, usb_shell, lobby_*, audio, mic, haptics, proximity, auto_sleep, volume_mount, beacon, launch_id,
    // bluetooth, stream_*, wifi_country, utc_offset), and pc_set belongs to this install.
    static final String[] FILES = {RootPassword.FILE, WifiCredential.FILE, SshSettings.KEYS, SshSettings.HOST,
        SshSettings.FROM, WivrnKey.FILE, PcAddress.FILE, PcAddress.AUTO_FILE, "optics.json"};
    // The on|off options: the preferences' keys and the file's.
    static final String LOBBY = "lobby_autostart";
    static final String WIFI_OFF = "wifi_off_before_launch";
    static final String USB_SHELL = "usb_debug_shell";
    static final String CARRY_FILES = "carry_firmware_calibration";
    static final String LOW_DELAY = "stream_low_delay";
    static final String DECODE_GUARD = "stream_decode_guard";
    // Sleep by itself when taken off; it needs the proximity setting.
    static final String AUTO_SLEEP = "auto_sleep";
    static final String[] SWITCHES = {LOBBY, WIFI_OFF, "wifi_restore_after_return",
        "report_after_return", "after_return_at_boot", USB_SHELL, CARRY_FILES,
        "lobby_controllers", "lobby_6dof", "mic", "haptics", "proximity", AUTO_SLEEP, "volume_for_linux", "addon_for_linux",
        LOW_DELAY, DECODE_GUARD};
    // Those that are off until the user turns them on; the others start on.
    private static final String[] OFF_AT_FIRST = {USB_SHELL, "volume_for_linux", "addon_for_linux",
        LOW_DELAY, DECODE_GUARD};
    static final String AUDIO = "audio";
    static final String[] AUDIO_VALUES = {"speaker", "headphone", "bluetooth", "off"};
    static final String BLUETOOTH = "bluetooth";
    static final String[] BLUETOOTH_VALUES = {"last", "on", "off"};
    // The size the PC renders a stream at, in %.
    static final String DETAIL = "stream_detail";
    static final String[] DETAIL_VALUES = {"100", "120", "140"};
    // The Wi-Fi radio's power saving in Linux: auto (off while a client streams), always off, always on.
    static final String WIFI_PS = "wifi_power_save";
    static final String[] WIFI_PS_VALUES = {"auto", "off", "on"};
    // The app's own preference: a change is in its copy but not yet in the file.
    static final String PREF_UNSAVED = "settings_unsaved";
    // The app's own preference: the file and the app's copy have been the same once in this install (read, not there,
    // or written). Until then the file's settings win over the app's, and a change that cannot be written is not marked
    // unsaved, so a reinstalled app never writes its fresh defaults over the file.
    static final String PREF_LOADED = "settings_loaded";
    // The app's own preference: the file's lines this app does not know, each with its newline.
    static final String PREF_OTHER = "settings_other";
    // What the user is told about a change made before that.
    static final String REPLACED = "The settings kept on this headset (" + PATH + ") were read only now and are used "
            + "from here on";
    static final String UNREAD = "The settings kept on this headset (" + PATH + ") have not been read yet: that needs "
            + "root. If there are any, they replace this change once root is granted: grant root first, then make the "
            + "change again";

    private SettingsStore() {
    }

    static final class Data {
        final TreeMap<String, String> opts = new TreeMap<String, String>();
        final TreeMap<String, byte[]> files = new TreeMap<String, byte[]>();
        final TreeSet<String> other = new TreeSet<String>();     // lines this app does not know, without the newline

        boolean isEmpty() {
            return opts.isEmpty() && files.isEmpty() && other.isEmpty();
        }

        // OTHER as one text, each line ending in a newline.
        String otherText() {
            StringBuilder b = new StringBuilder();
            for (String l : other) {
                b.append(l).append('\n');
            }
            return b.toString();
        }

        boolean same(Data o) {
            if (!opts.equals(o.opts) || !other.equals(o.other) || !files.keySet().equals(o.files.keySet())) {
                return false;
            }
            for (Map.Entry<String, byte[]> e : files.entrySet()) {
                if (!Arrays.equals(e.getValue(), o.files.get(e.getKey()))) {
                    return false;
                }
            }
            return true;
        }
    }

    static boolean known(String[] list, String s) {
        for (String x : list) {
            if (x.equals(s)) {
                return true;
            }
        }
        return false;
    }

    // What a switch never set by the user is.
    static boolean defaultOn(String key) {
        return !known(OFF_AT_FIRST, key);
    }

    private static boolean knownOpt(String key) {
        return known(SWITCHES, key) || AUDIO.equals(key) || BLUETOOTH.equals(key) || DETAIL.equals(key)
                || WIFI_PS.equals(key) || WifiCountry.KEY.equals(key);
    }

    // Whether VALUE is one KEY can take.
    static boolean validOpt(String key, String value) {
        if (known(SWITCHES, key)) {
            return "on".equals(value) || "off".equals(value);
        }
        return AUDIO.equals(key) && known(AUDIO_VALUES, value)
                || BLUETOOTH.equals(key) && known(BLUETOOTH_VALUES, value)
                || DETAIL.equals(key) && known(DETAIL_VALUES, value)
                || WIFI_PS.equals(key) && known(WIFI_PS_VALUES, value)
                || WifiCountry.KEY.equals(key) && WifiCountry.valid(value);
    }

    // --- the file's text --------------------------------------------------------------------------------------------

    static String format(Data d) {
        StringBuilder b = new StringBuilder(HEADER).append('\n');
        for (Map.Entry<String, String> e : d.opts.entrySet()) {
            b.append("opt ").append(e.getKey()).append(' ').append(e.getValue()).append('\n');
        }
        for (Map.Entry<String, byte[]> e : d.files.entrySet()) {
            b.append("file ").append(e.getKey()).append(' ')
                    .append(Bytes.base64(e.getValue())).append('\n');
        }
        b.append(d.otherText());
        String body = b.toString();
        return body + "end " + Bytes.sha256(body.getBytes(StandardCharsets.UTF_8)) + "\n";
    }

    // The settings in TEXT, or IllegalArgumentException("why") when the file is damaged.
    static Data parse(String text) {
        if (text == null || text.isEmpty()) {
            throw new IllegalArgumentException("empty");
        }
        byte[] all = text.getBytes(StandardCharsets.UTF_8);
        if (all.length > MAX) {
            throw new IllegalArgumentException(all.length + " bytes, more than " + MAX);
        }
        if (!text.endsWith("\n")) {
            throw new IllegalArgumentException("cut short (no newline at the end)");
        }
        int lastStart = text.lastIndexOf('\n', text.length() - 2) + 1;
        String last = text.substring(lastStart, text.length() - 1);
        String body = text.substring(0, lastStart);
        if (!body.startsWith(HEADER + "\n")) {
            throw new IllegalArgumentException("not a settings file (no '" + HEADER + "' line)");
        }
        if (!last.equals("end " + Bytes.sha256(body.getBytes(StandardCharsets.UTF_8)))) {
            throw new IllegalArgumentException("cut short or changed (its end line does not match)");
        }
        Data d = new Data();
        String[] lines = body.split("\n");
        for (int i = 1; i < lines.length; i++) {
            String[] w = lines[i].split(" ", -1);
            if (w[0].equals("opt") && w.length == 3) {
                if (validOpt(w[1], w[2])) {
                    d.opts.put(w[1], w[2]);
                } else if (!knownOpt(w[1])) {
                    d.other.add(lines[i]);
                }
            } else if (w[0].equals("file") && w.length == 3) {
                if (known(FILES, w[1])) {
                    byte[] b = Bytes.unbase64(w[2]);
                    if (b == null) {
                        throw new IllegalArgumentException("line " + (i + 1) + ": " + w[1] + " is not base64");
                    }
                    if (b.length > FILE_MAX) {
                        throw new IllegalArgumentException("line " + (i + 1) + ": " + w[1] + " is too large");
                    }
                    d.files.put(w[1], b);
                } else {
                    d.other.add(lines[i]);
                }
            } else if (w[0].equals("opt") || w[0].equals("file")) {
                throw new IllegalArgumentException("line " + (i + 1) + " is malformed");
            } else if (!lines[i].isEmpty()) {
                d.other.add(lines[i]);
            }
        }
        return d;
    }

    // --- the app's copy ---------------------------------------------------------------------------------------------

    // The settings in the app's copy: FILES in USERDIR, the options PREFS holds (a preference never set is left out:
    // its default applies wherever the settings are read).
    static Data fromLocal(File userDir, Map<String, ?> prefs) {
        Data d = new Data();
        for (String n : FILES) {
            File f = new File(userDir, n);
            if (f.isFile() && f.length() <= FILE_MAX) {
                try {
                    d.files.put(n, Bytes.read(new FileInputStream(f), FILE_MAX));
                } catch (IOException e) {
                    // unreadable: left out
                }
            }
        }
        for (String k : SWITCHES) {
            Object v = prefs.get(k);
            if (v instanceof Boolean) {
                d.opts.put(k, ((Boolean) v) ? "on" : "off");
            }
        }
        Object a = prefs.get(AUDIO);
        if (a instanceof String && known(AUDIO_VALUES, (String) a)) {
            d.opts.put(AUDIO, (String) a);
        }
        Object b = prefs.get(BLUETOOTH);
        if (b instanceof String && known(BLUETOOTH_VALUES, (String) b)) {
            d.opts.put(BLUETOOTH, (String) b);
        }
        Object s = prefs.get(DETAIL);
        if (s instanceof String && known(DETAIL_VALUES, (String) s)) {
            d.opts.put(DETAIL, (String) s);
        }
        Object w = prefs.get(WIFI_PS);
        if (w instanceof String && known(WIFI_PS_VALUES, (String) w)) {
            d.opts.put(WIFI_PS, (String) w);
        }
        Object c = prefs.get(WifiCountry.KEY);
        if (c instanceof String && WifiCountry.valid((String) c)) {
            d.opts.put(WifiCountry.KEY, (String) c);
        }
        Object o = prefs.get(PREF_OTHER);
        if (o instanceof String) {
            for (String l : ((String) o).split("\n")) {
                if (!l.isEmpty()) {
                    d.other.add(l);
                }
            }
        }
        return d;
    }

    // The settings' FILES into USERDIR (each readable by the app only, replaced in one rename); those the settings do
    // not hold are removed. Only names from FILES are ever written or removed.
    static void toLocal(Data d, File userDir) throws IOException {
        for (String n : FILES) {
            byte[] b = d.files.get(n);
            if (b != null) {
                Bytes.store(userDir, n, b);
            } else {
                File f = new File(userDir, n);
                if (f.exists() && !f.delete()) {
                    throw new IOException("cannot remove " + n);
                }
            }
        }
    }

    // The preference values for the settings' options: KEY -> Boolean (switches) or String (the others). Keys of
    // SWITCHES, AUDIO, BLUETOOTH, DETAIL, WIFI_PS and WifiCountry.KEY missing here are to be removed from the
    // preferences (their defaults apply).
    static Map<String, Object> prefValues(Data d) {
        Map<String, Object> m = new TreeMap<String, Object>();
        for (Map.Entry<String, String> e : d.opts.entrySet()) {
            m.put(e.getKey(), known(SWITCHES, e.getKey()) ? (Object) Boolean.valueOf("on".equals(e.getValue()))
                    : e.getValue());
        }
        return m;
    }

    // --- store.sh's output ------------------------------------------------------------------------------------------

    static final class Out {
        int end = -1;
        String stop;
        final List<String> data = new ArrayList<String>();
        final List<String[]> facts = new ArrayList<String[]>();
        final List<String> lines = new ArrayList<String>();

        boolean ok() {
            return end == 0;
        }

        String fact(String k) {
            for (String[] f : facts) {
                if (f[0].equals(k)) {
                    return f[1];
                }
            }
            return null;
        }

        List<String> all(String k) {
            List<String> l = new ArrayList<String>();
            for (String[] f : facts) {
                if (f[0].equals(k)) {
                    l.add(f[1]);
                }
            }
            return l;
        }

        // Why it failed, in words.
        String why() {
            return stop != null ? stop : end < 0 ? "su refused or failed (no working su?)" : "failed (" + end + ")";
        }
    }

    // store.sh's lines: `OQVR_STORE LEVEL STEP TEXT` (status lines; the first stop is kept), `OQVR_STORE_FACT K V`,
    // `OQVR_STORE_DATA LINE`, `OQVR_STORE_END RC`. Other lines are kept as status lines.
    static Out parseOut(String output) {
        Out o = new Out();
        for (String l : output.split("\n", -1)) {
            if (l.startsWith("OQVR_STORE_DATA ")) {
                o.data.add(l.substring(16));
            } else if (l.startsWith("OQVR_STORE_END ")) {
                try {
                    o.end = Integer.parseInt(l.substring(15).trim());
                } catch (NumberFormatException e) {
                    o.end = 1;
                }
            } else if (l.startsWith("OQVR_STORE_FACT ")) {
                String[] w = l.substring(16).split(" ", 2);
                o.facts.add(new String[] {w[0], w.length > 1 ? w[1] : ""});
            } else if (l.startsWith("OQVR_STORE ")) {
                String[] w = l.split(" ", 4);
                String level = w.length > 1 ? w[1] : "";
                String text = w.length > 3 ? w[3] : "";
                if (level.equals("stop") && o.stop == null) {
                    o.stop = text;
                }
                o.lines.add((level.equals("stop") ? "STOP " : level.equals("warn") ? "WARNING " : "")
                        + "storage: " + text);
            } else if (!l.trim().isEmpty()) {
                o.lines.add("  " + l);
            }
        }
        return o;
    }

    // What a read found.
    static final class Loaded {
        static final String NONE = "none";
        static final String OK = "ok";
        static final String DAMAGED = "damaged";
        static final String FAILED = "failed";
        final String state;
        final Data data;
        final String why;
        // store.sh's word for what is there (none, unusable, or the file's sha256), which a write must name.
        final String found;

        Loaded(String state, Data data, String why, String found) {
            this.state = state;
            this.data = data;
            this.why = why;
            this.found = found;
        }
    }

    static Loaded loaded(Out o) {
        String found = o.fact("settings_found");
        if (!o.ok() || found == null) {
            return new Loaded(Loaded.FAILED, null, o.why(), null);
        }
        if (found.equals("none")) {
            return new Loaded(Loaded.NONE, null, null, found);
        }
        if (found.equals("unusable")) {
            return new Loaded(Loaded.DAMAGED, null, o.fact("settings_why"), found);
        }
        StringBuilder b = new StringBuilder();
        for (String l : o.data) {
            b.append(l).append('\n');
        }
        try {
            return new Loaded(Loaded.OK, parse(b.toString()), null, found);
        } catch (IllegalArgumentException e) {
            return new Loaded(Loaded.DAMAGED, null, e.getMessage(), found);
        }
    }

    // What the start does with a read and the app's copy: "use" the file (fill the app's copy from it), "write" the
    // app's copy (no file yet, or a change the file has not got), "keep" (the file is damaged or unreadable: the
    // app's copy stays, the file is left as it is), or "nothing" (both empty or the same).
    static String plan(Loaded l, Data local, boolean unsaved) {
        if (l.state.equals(Loaded.FAILED) || l.state.equals(Loaded.DAMAGED)) {
            return "keep";
        }
        if (unsaved) {
            return "write";
        }
        if (l.state.equals(Loaded.NONE)) {
            return local.isEmpty() ? "nothing" : "write";
        }
        return l.data.same(local) ? "nothing" : "use";
    }

    // What a save does with the read right before it: "keep" (nothing was learnt: nothing is written), "use" (settings
    // of an earlier install that this one has not taken yet: they win) or "write". LOADED: PREF_LOADED.
    static String savePlan(Loaded l, boolean loaded) {
        if (l.state.equals(Loaded.FAILED)) {
            return "keep";
        }
        return l.state.equals(Loaded.OK) && !loaded ? "use" : "write";
    }

    // store.sh's write in the place of what the read L found: a file whose settings could not be taken is kept.
    static String writeVerb(Loaded l) {
        return "write " + l.found + (l.state.equals(Loaded.DAMAGED) ? " keep" : "");
    }

    // --- through su -------------------------------------------------------------------------------------------------

    // store.sh VERB through su, with INPUT on its standard input (or none); at most MAX * 2 bytes of output are read.
    static Out run(File script, String verb, byte[] input) throws IOException, InterruptedException {
        return parseOut(Su.capture("sh " + script.getAbsolutePath() + " " + verb, input, 2 * MAX, Su.SCRIPT_MS));
    }

    // --- sizes for people -------------------------------------------------------------------------------------------

    static String size(long b) {
        if (b < 1024) {
            return b + " bytes";
        }
        String[] u = {"KiB", "MiB", "GiB", "TiB"};
        double v = b;
        int i = -1;
        while (v >= 1024 && i < u.length - 1) {
            v /= 1024;
            i++;
        }
        return String.format(Locale.ROOT, v >= 100 ? "%.0f %s" : "%.1f %s", v, u[i]);
    }
}
