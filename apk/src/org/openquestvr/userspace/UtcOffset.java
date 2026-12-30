// SPDX-License-Identifier: GPL-3.0-or-later
//
// The time zone for Linux's clock in the system menu, kept beside the other user settings at every launch and carried by
// UserBundle as utc_offset. Linux has no zone data and no way to ask, so it gets what Android knows: one line, the
// offset from UTC in seconds, and with it the time (seconds since 1970) and the new offset of the next change of the
// clocks, if there is one within a year: "36000 1791043200 39600". A session that runs past a second change shows the
// wrong hour until the next launch. Plain Java only (no Android classes), so the build's tests run it on the JDK.
package org.openquestvr.userspace;

import java.util.TimeZone;

final class UtcOffset {
    static final String FILE = "utc_offset";
    static final int BYTES = 64;
    private static final long DAY = 86400;

    private UtcOffset() {
    }

    static String text(TimeZone zone, long nowMs) {
        long now = nowMs / 1000;
        int off = at(zone, now);
        for (long day = now + DAY; day <= now + 366 * DAY; day += DAY) {
            if (at(zone, day) == off) {
                continue;
            }
            long before = day - DAY;
            long after = day;
            while (after - before > 1) {
                long mid = (before + after) / 2;
                if (at(zone, mid) == off) {
                    before = mid;
                } else {
                    after = mid;
                }
            }
            return off + " " + after + " " + at(zone, after) + "\n";
        }
        return off + "\n";
    }

    private static int at(TimeZone zone, long s) {
        return zone.getOffset(s * 1000) / 1000;
    }
}
