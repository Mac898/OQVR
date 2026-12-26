// SPDX-License-Identifier: GPL-3.0-or-later
//
// The launch's timing marks, for the app's log: the app's own steps (SystemClock.elapsedRealtime) and launch.sh's
// (`OQVR_MARK STEP SECONDS`, /proc/uptime: the same clock, the time since boot), each said as
// `time: STEP T s (+D)`, T since the launch began and D since the mark before. The lines go to the log as they come,
// so the last ones before the loader are kept across the jump. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.util.Locale;

final class LaunchTimes {
    private final long start;
    private long last;

    LaunchTimes(long nowMs) {
        start = nowMs;
        last = nowMs;
    }

    // The line for a mark at atMs (milliseconds on the boot clock).
    String mark(String step, long atMs) {
        String s = String.format(Locale.ROOT, "time: %s %.2f s (+%.2f)", step, (atMs - start) / 1000.0,
                (atMs - last) / 1000.0);
        last = atMs;
        return s;
    }

    // launch.sh's `OQVR_MARK STEP SECONDS` line -> {step, milliseconds}, or null when it is not one.
    static Object[] scriptMark(String line) {
        String[] w = line.trim().split(" ");
        if (w.length != 3 || !w[0].equals("OQVR_MARK") || !w[1].matches("[a-z][a-z0-9-]{0,31}")
                || !w[2].matches("[0-9]{1,9}(\\.[0-9]{1,3})?")) {
            return null;
        }
        String[] p = w[2].split("\\.");
        long ms = Long.parseLong(p[0]) * 1000;
        if (p.length == 2) {
            ms += Long.parseLong((p[1] + "00").substring(0, 3));
        }
        return new Object[] {w[1], ms};
    }
}
