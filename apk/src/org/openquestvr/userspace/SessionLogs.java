// SPDX-License-Identifier: GPL-3.0-or-later
//
// The last sessions' logs for the report: Linux copies them to the read-write volume while it runs, and the volume tool
// reads them back (`oqvr-volume.bin logs`, volume/logs.h: read only, sections in after.sh's form). They are unredacted
// on the volume and here; Report.zip redacts every entry, these included. Plain Java: tested on the JDK.
package org.openquestvr.userspace;

import java.io.File;
import java.io.IOException;
import java.io.StringReader;
import java.util.LinkedHashMap;
import java.util.Map;

final class SessionLogs {
    // The entry saying which session is which, or why there are none.
    static final String INDEX = "session-logs";
    // Above the tool's own bound (LOGS_OUT_MAX), so that its last lines are never cut off.
    static final int MAX = 8 << 20;

    private SessionLogs() {
    }

    // The tool's sections into the report's entries; returns the line for the app's status. Never fails the report.
    static String add(File tool, Map<String, String> entries) {
        String out;
        try {
            out = Su.capture(tool.getAbsolutePath() + " logs", null, MAX, Su.TOOL_MS);
        } catch (IOException x) {
            out = "OQVR_VOLUME stop " + Bytes.why(x) + "\nOQVR_VOLUME_END 1\n";
        } catch (InterruptedException x) {
            Thread.currentThread().interrupt();
            out = "OQVR_VOLUME stop interrupted\nOQVR_VOLUME_END 1\n";
        }
        return merge(out, entries);
    }

    static String merge(String out, Map<String, String> entries) {
        LinkedHashMap<String, String> sec;
        try {
            sec = Report.parse(new StringReader(out));
        } catch (IOException x) {
            sec = new LinkedHashMap<String, String>();
        }
        Volume.Result r = Volume.parse(ownLines(out));
        StringBuilder b = new StringBuilder("The last sessions' own logs, from the read-write volume: logN-NAME is "
                + "NAME of the Nth newest session\n(logN-session: its boot, its launch's tag, how far the copies go). "
                + "Linux copies them once a minute and at the return.\n");
        for (String l : r.lines) {
            b.append(l).append('\n');
        }
        entries.put(INDEX, b.append(r.summary()).append('\n').toString());
        for (Map.Entry<String, String> s : sec.entrySet()) {
            if (s.getKey().matches("log[0-9]+-.*")) {
                entries.put(s.getKey(), s.getValue());
            }
        }
        return "session logs on the volume: " + r.summary();
    }

    // The tool's own lines: a section's are behind a '|'.
    private static String ownLines(String out) {
        StringBuilder b = new StringBuilder();
        int at = 0;
        while (at < out.length()) {
            int nl = out.indexOf('\n', at);
            int end = nl < 0 ? out.length() : nl;
            if (out.startsWith("OQVR_VOLUME", at)) {
                b.append(out, at, end).append('\n');
            }
            at = end + 1;
        }
        return b.toString();
    }
}
