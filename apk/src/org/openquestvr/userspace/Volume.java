// SPDX-License-Identifier: GPL-3.0-or-later
//
// The read-write volume's pure parts: the size the user types (whole GiB), the battery rule for a create, and the
// reading of the volume tool's output (assets/oqvr/bin/oqvr-volume.bin, volume/oqvr-volume.c: `OQVR_VOLUME
// info|ok|stop TEXT`, `OQVR_VOLUME_FACT KEY VALUE`, last `OQVR_VOLUME_END RC`) into status lines and one summary.
// Launcher runs the tool through su; MainActivity shows the screen.
package org.openquestvr.userspace;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

final class Volume {
    static final String TOOL = "oqvr-volume.bin";
    static final String OPT_FOR_LINUX = "volume_for_linux";
    static final String PREF_STATE = "volume_state";
    static final int MIN_GIB = 1;
    static final int MAX_GIB = 32;
    static final int DEFAULT_GIB = 12;
    // A create writes the whole volume to userdata: only at this battery level or more.
    static final int MIN_BATTERY = 25;

    private Volume() {
    }

    // The tool's size argument (MiB) for a typed number of GiB; null if it is not a whole number in range.
    static String sizeMib(String gib) {
        String t = gib == null ? "" : gib.trim();
        if (!t.matches("[0-9]{1,3}")) {
            return null;
        }
        int g = Integer.parseInt(t);
        return g < MIN_GIB || g > MAX_GIB ? null : Integer.toString(g * 1024);
    }

    // Why a create may not start at this battery level (percent, -1 unknown), or null when it may.
    static String batteryRefusal(int pct) {
        if (pct < 0) {
            return "battery level unknown: a create needs " + MIN_BATTERY + " % or more";
        }
        return pct < MIN_BATTERY ? "battery at " + pct + " %: a create needs " + MIN_BATTERY + " % or more" : null;
    }

    static final class Result {
        int end = -1;
        String stop;
        String ok;
        final List<String> lines = new ArrayList<String>();
        final Map<String, String> facts = new LinkedHashMap<String, String>();

        boolean passed() {
            return end == 0;
        }

        // One line for the screen: what the tool last said, or why it gave no result.
        String summary() {
            if (end < 0) {
                return "no result (root refused, or the tool stopped part-way)";
            }
            if (end != 0) {
                return "stopped: " + (stop != null ? stop : "exit " + end);
            }
            return ok != null ? ok : "done";
        }
    }

    // One output line into r; returns the status line to show, or null for none.
    static String line(Result r, String l) {
        if (l.startsWith("OQVR_VOLUME_END ")) {
            try {
                r.end = Integer.parseInt(l.substring(16).trim());
            } catch (NumberFormatException e) {
                r.end = 1;
            }
            return null;
        }
        if (l.startsWith("OQVR_VOLUME_FACT ")) {
            String[] w = l.split(" ", 3);
            if (w.length == 3) {
                r.facts.put(w[1], w[2]);
            }
            return null;
        }
        if (l.startsWith("OQVR_VOLUME ")) {
            String[] w = l.split(" ", 3);
            String kind = w.length > 1 ? w[1] : "";
            String text = w.length > 2 ? w[2] : "";
            if (kind.equals("stop")) {
                r.stop = text;
                return "STOP volume: " + text;
            }
            if (kind.equals("ok")) {
                r.ok = text;
            }
            return "volume: " + text;
        }
        return l.trim().isEmpty() ? null : "volume:   " + l;
    }

    static Result parse(String out) {
        Result r = new Result();
        for (String l : out.split("\n")) {
            String s = line(r, l);
            if (s != null) {
                r.lines.add(s);
            }
        }
        return r;
    }
}
