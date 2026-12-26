// SPDX-License-Identifier: GPL-3.0-or-later
//
// The firmware and calibration scan: collect.sh's lines (read through Android's mounts by root) against the list of
// firmware files this APK's image was built with (assets/oqvr/firmware.txt: `oqvr-firmware 1`, then `fw NAME SHA256`
// lines; a build may carry none). Linux uses the firmware in the version this headset has, so another version is one
// note per part of the headset, and a missing or unreadable file a warning naming what it affects; never a stop.
// The Bluetooth patch and NVM files are compared by the list's `bt SHA256` lines (the digests of the tested files,
// whatever the name): a kind none of whose files is listed is in another version. Calibration files are reported as
// present or missing only.
// The headset MCU's firmware (Android installs it on the MCU; it stays there under Linux) is listed with its size and
// sha256 for the report, never compared or warned about.
// Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

final class Collect {
    static final String KNOWN = "oqvr/firmware.txt";

    // DIR/IMAGE.mdt and .bNN: a split image (group 1) and its segments.
    static final Pattern SPLIT = Pattern.compile("(.*/(?:venus|adsp))\\.(?:mdt|b[0-9][0-9])");

    final List<String> lines = new ArrayList<String>();
    // The headset MCU's firmware as Android keeps it (for the report's versions too).
    final List<String> mcu = new ArrayList<String>();
    final List<String> warnings = new ArrayList<String>();
    boolean done;

    private Collect() {
    }

    // What a file is for, in the user's words.
    static String feature(String name) {
        String n = name.substring(name.lastIndexOf('/') + 1);
        if (n.startsWith("a650_")) {
            return "the GPU";
        }
        if (name.startsWith("ath11k/")) {
            return "Wi-Fi";
        }
        if (n.startsWith("venus.")) {
            return "the video decoder (streaming from a PC)";
        }
        if (n.startsWith("adsp.") || n.equals("CM710X.bin") || n.equals("mic")) {
            return "audio";
        }
        if (n.startsWith("htbtfw") || n.startsWith("htnv")) {
            return "Bluetooth";
        }
        if (n.equals("wlan_mac.bin")) {
            return "Wi-Fi's own MAC address (a random one is used instead)";
        }
        if (n.startsWith("camera_") || n.startsWith("imu_") || n.startsWith("mag_")) {
            return "head tracking";
        }
        if (name.startsWith("calibration/display/")) {
            return "the display's correction";
        }
        if (n.startsWith("IPD_")) {
            return "the lens distance reading";
        }
        return "a part of Linux";
    }

    static Map<String, String> known(String text) {
        Map<String, String> k = new HashMap<String, String>();
        if (text == null || !text.startsWith("oqvr-firmware 1\n")) {
            return null;
        }
        for (String l : text.split("\n")) {
            String[] w = l.trim().split(" +");
            if (w.length == 3 && w[0].equals("fw") && w[2].matches("[0-9a-f]{64}")) {
                k.put(w[1], w[2]);
            }
        }
        return k;
    }

    // The list's Bluetooth digests (null: no list).
    static Set<String> btKnown(String text) {
        if (text == null || !text.startsWith("oqvr-firmware 1\n")) {
            return null;
        }
        Set<String> k = new HashSet<String>();
        for (String l : text.split("\n")) {
            String[] w = l.trim().split(" +");
            if (w.length == 2 && w[0].equals("bt") && w[1].matches("[0-9a-f]{64}")) {
                k.add(w[1]);
            }
        }
        return k;
    }

    static Collect of(String output, Map<String, String> known) {
        return of(output, known, null);
    }

    // collect.sh's output against the known list and its Bluetooth digests (null: this build carries none).
    static Collect of(String output, Map<String, String> known, Set<String> btKnown) {
        Collect c = new Collect();
        int fw = 0;
        int same = 0;
        int units = 0;
        // What another version of the firmware is for, with the images it is in.
        Map<String, Set<String>> own = new TreeMap<String, Set<String>>();
        // Every firmware file the scan named, with its sha256 ("" for a missing one).
        Map<String, String> seen = new HashMap<String, String>();
        // Bluetooth, per kind (the name without its ROM digits): whether one of its files is listed, and the others.
        Map<String, Boolean> btOk = new LinkedHashMap<String, Boolean>();
        List<String> btOther = new ArrayList<String>();
        List<String> btMissing = new ArrayList<String>();
        for (String l : output.split("\n")) {
            String[] w = l.trim().split(" +");
            if (w.length >= 2 && w[0].equals("OQVR_COLLECT_END")) {
                c.done = w[1].equals("0");
                continue;
            }
            if (w.length < 3 || !w[0].equals("OQVR_COLLECT")) {
                continue;
            }
            String kind = w[1];
            String name = w[2];
            if (kind.equals("fw") && w.length >= 6) {
                fw++;
                String want = known == null ? null : known.get(name);
                String state;
                seen.put(name, w[4]);
                if (!readable(w)) {
                    state = "UNREADABLE";
                    c.warnings.add(name + " on this headset is empty or cannot be read: " + feature(name)
                            + " may not start");
                } else if (known == null || known.isEmpty()) {
                    state = "found";
                } else if (w[4].equals(want)) {
                    state = "same as this build's";
                    same++;
                } else {
                    state = "another version than this build's, used as it is";
                    other(own, name);
                }
                c.lines.add("firmware " + name + " " + w[3] + " B sha256 " + w[4] + " (" + w[5] + "): " + state);
            } else if (kind.equals("fw-missing")) {
                fw++;
                seen.put(name, "");
                c.lines.add("firmware " + name + ": not found");
                c.warnings.add(name + " not found on this headset: " + feature(name) + " may not start");
            } else if (kind.equals("bt") && w.length >= 6) {
                String k = btKind(name);
                boolean ok = btKnown != null && btKnown.contains(w[4]);
                btOk.put(k, ok || Boolean.TRUE.equals(btOk.get(k)));
                if (!readable(w)) {
                    c.warnings.add(name + " on this headset is empty or cannot be read: Bluetooth may not start");
                } else if (!ok) {
                    btOther.add(name + " sha256 " + w[4]);
                }
                c.lines.add("firmware " + name + " " + w[3] + " B sha256 " + w[4] + " (" + w[5] + "): "
                        + (btKnown == null ? "found" : ok ? "same as this build's"
                        : "not this build's version"));
            } else if (kind.equals("bt-missing")) {
                btOk.put(btKind(name), false);
                btMissing.add(name + " not found");
                c.lines.add("firmware " + name + ": not found");
                c.warnings.add(name + " not found on this headset: Bluetooth may not start");
            } else if (kind.equals("unit")) {
                units++;
                c.lines.add("calibration " + name + ": present" + (w.length >= 4 ? ", " + w[3] + " B" : ""));
            } else if (kind.equals("unit-missing")) {
                c.lines.add("calibration " + name + ": not found");
                c.warnings.add("calibration " + name + " not found: " + feature(name) + " uses a default");
            } else if (kind.equals("online")) {
                c.lines.add("calibration online/: " + name + " files");
            } else if (kind.equals("mcu") && w.length >= 6) {
                c.mcu.add("mcu_firmware " + name + " " + w[3] + " B sha256 " + w[4] + " (" + w[5] + ")");
            } else if (kind.equals("mcu-missing")) {
                c.mcu.add("mcu_firmware " + name + ": not found");
            }
        }
        // A split image in the listed version has the listed segments (another version may have others).
        if (known != null) {
            for (String name : new TreeSet<String>(known.keySet())) {
                Matcher m = SPLIT.matcher(name);
                String mdt = m.matches() ? m.group(1) + ".mdt" : null;
                if (mdt != null && !seen.containsKey(name) && known.containsKey(mdt)
                        && known.get(mdt).equals(seen.get(mdt))) {
                    c.lines.add("firmware " + name + ": not found");
                    c.warnings.add(name + " not found on this headset: " + feature(name) + " may not start");
                }
            }
        }
        if (!btOk.isEmpty() && (btKnown == null || btKnown.isEmpty())) {
            c.lines.add(0, "Bluetooth firmware: not compared (this build has no list)");
        } else if (!btOk.isEmpty()) {
            StringBuilder u = new StringBuilder();
            for (String o : btOther) {
                String n = o.split(" ")[0];
                if (!Boolean.TRUE.equals(btOk.get(btKind(n)))) {
                    u.append(u.length() == 0 ? "" : "; ").append(o);
                    other(own, n);
                }
            }
            c.lines.add(0, "Bluetooth firmware: " + (u.length() > 0 ? "another version (" + u + ")"
                    : btOk.containsValue(false) ? "not complete " + btMissing : "known"));
        }
        for (Map.Entry<String, Set<String>> e : own.entrySet()) {
            StringBuilder n = new StringBuilder();
            for (String i : e.getValue()) {
                n.append(n.length() == 0 ? "" : ", ").append(i);
            }
            c.warnings.add("the firmware for " + e.getKey() + " (" + n + ") on this headset is another version than the "
                    + "one this build was tested with. Linux uses this headset's own; if that part does not work, send "
                    + "a report");
        }
        if (!c.done) {
            c.warnings.add("the scan did not finish");
        }
        c.lines.addAll(c.mcu);
        c.lines.add(0, "scan: " + fw + " firmware files, " + (known == null ? "no list of known files in this build"
                : same + " the same as this build's") + "; " + units + " calibration files present");
        return c;
    }

    // A scan line's size and sha256 are those of a file that could be read and is not empty.
    private static boolean readable(String[] w) {
        return w[3].matches("[0-9]*[1-9][0-9]*") && w[4].matches("[0-9a-f]{64}");
    }

    // File name's image (venus for its segments) under what it is for, in own.
    private static void other(Map<String, Set<String>> own, String name) {
        Matcher m = SPLIT.matcher(name);
        String image = m.matches() ? m.group(1) : name;
        Set<String> s = own.get(feature(name));
        if (s == null) {
            s = new TreeSet<String>();
            own.put(feature(name), s);
        }
        s.add(image.substring(image.lastIndexOf('/') + 1));
    }

    // The warnings for the firmware a launch carries, from userfiles.sh's list of it (`firmware/NAME SIZE SHA256`
    // lines). What is missing is not in that list: userfiles.sh names it itself.
    static List<String> carried(String inputs, Map<String, String> known, Set<String> btKnown) {
        StringBuilder b = new StringBuilder();
        for (String l : inputs.split("\n")) {
            String[] w = l.split(" ");
            if (w.length == 3 && w[0].startsWith("firmware/")) {
                String n = w[0].substring("firmware/".length());
                b.append("OQVR_COLLECT ").append(n.startsWith("qca/") ? "bt " : "fw ").append(n).append(' ')
                        .append(w[1]).append(' ').append(w[2]).append(" -\n");
            }
        }
        return of(b.append("OQVR_COLLECT_END 0\n").toString(), known, btKnown).warnings;
    }

    // qca/htnv20.bin -> qca/htnv.bin; qca/htnv??.bin (a missing kind) the same.
    static String btKind(String name) {
        return name.replaceAll("(htbtfw|htnv)(..)\\.", "$1.");
    }

    String text() {
        StringBuilder b = new StringBuilder();
        for (String l : lines) {
            b.append(l).append('\n');
        }
        for (String w : warnings) {
            b.append("WARNING ").append(w).append('\n');
        }
        return b.toString();
    }
}
