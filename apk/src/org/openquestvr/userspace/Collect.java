// SPDX-License-Identifier: GPL-3.0-or-later
//
// The firmware and calibration scan: collect.sh's lines (read through Android's mounts by root) against the list of
// firmware files this APK's image was built with (assets/oqvr/firmware.txt: `oqvr-firmware 1`, then `fw NAME SHA256`
// lines; a build may carry none). A missing or different file is a warning naming what it affects, never a stop.
// The Bluetooth patch and NVM files are checked against the list's `bt SHA256` lines instead (the digests Linux's
// Bluetooth driver is allowed to download, whatever the file's name): a file of a kind none of whose files is listed
// is named with its digest, since Linux will not use it. Calibration files are reported as present or missing only.
// Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

final class Collect {
    static final String KNOWN = "oqvr/firmware.txt";

    final List<String> lines = new ArrayList<String>();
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
        // Bluetooth, per kind (the name without its ROM digits): whether one of its files is listed, and the others.
        Map<String, Boolean> btOk = new LinkedHashMap<String, Boolean>();
        List<String> btOther = new ArrayList<String>();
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
                if (known == null) {
                    state = "found";
                } else if (want == null) {
                    state = "found (not in this build's list)";
                } else if (want.equals(w[4])) {
                    state = "same as this build's";
                    same++;
                } else {
                    state = "DIFFERS from this build's";
                    c.warnings.add(name + " on this headset differs from the one this build was tested with: "
                            + feature(name) + " may not start");
                }
                c.lines.add("firmware " + name + " " + w[3] + " B sha256 " + w[4] + " (" + w[5] + "): " + state);
            } else if (kind.equals("fw-missing")) {
                fw++;
                c.lines.add("firmware " + name + ": not found");
                c.warnings.add(name + " not found on this headset: " + feature(name) + " may not start");
            } else if (kind.equals("bt") && w.length >= 6) {
                String k = btKind(name);
                boolean ok = btKnown != null && btKnown.contains(w[4]);
                btOk.put(k, ok || Boolean.TRUE.equals(btOk.get(k)));
                if (!ok) {
                    btOther.add(name + " sha256 " + w[4]);
                }
                c.lines.add("firmware " + name + " " + w[3] + " B sha256 " + w[4] + " (" + w[5] + "): "
                        + (btKnown == null ? "found" : ok ? "on this build's Bluetooth list" : "not on this build's "
                        + "Bluetooth list"));
            } else if (kind.equals("bt-missing")) {
                btOk.put(btKind(name), false);
                btOther.add(name + " not found");
                c.lines.add("firmware " + name + ": not found");
            } else if (kind.equals("unit")) {
                units++;
                c.lines.add("calibration " + name + ": present" + (w.length >= 4 ? ", " + w[3] + " B" : ""));
            } else if (kind.equals("unit-missing")) {
                c.lines.add("calibration " + name + ": not found");
                c.warnings.add("calibration " + name + " not found: " + feature(name) + " uses a default");
            } else if (kind.equals("online")) {
                c.lines.add("calibration online/: " + name + " files");
            }
        }
        if (!btOk.isEmpty()) {
            boolean all = btKnown != null && !btOk.containsValue(false);
            StringBuilder u = new StringBuilder();
            for (String o : btOther) {
                if (!Boolean.TRUE.equals(btOk.get(btKind(o.split(" ")[0])))) {
                    u.append(u.length() == 0 ? "" : "; ").append(o);
                }
            }
            c.lines.add(0, "Bluetooth firmware: " + (all ? "known" : "unknown (" + u + ")"));
            if (!all) {
                c.warnings.add("Bluetooth firmware unknown to this build (" + u + "): Bluetooth stays off under Linux");
            }
        }
        if (!c.done) {
            c.warnings.add("the scan did not finish");
        }
        c.lines.add(0, "scan: " + fw + " firmware files, " + (known == null ? "no list of known files in this build"
                : same + " the same as this build's") + "; " + units + " calibration files present");
        return c;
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
